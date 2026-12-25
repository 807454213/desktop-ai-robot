#include "audio/audio.hpp"
#include <sapi.h>
#include <algorithm>
#include <cwctype>
#include <cwchar>

namespace robot::audio {
namespace {
int digit(wchar_t c) {
    if(c>=L'0' && c<=L'9') return c-L'0';
    if(c==L'两') return 2;
    if(c==L'〇') return 0;
    size_t i=std::wstring_view(L"零一二三四五六七八九").find(c);
    return i==std::wstring_view::npos ? -1 : int(i);
}
int number(std::wstring_view s) {
    if(s.empty() || s.size()>5) return -1;
    auto pos=s.find(L'十');
    if(pos!=s.npos) {
        if(pos>1 || s.size()>pos+2) return -1;
        int a=pos?digit(s.front()):1, b=pos+1<s.size()?digit(s.back()):0;
        return a>0 && b>=0 ? a*10+b : -1;
    }
    int v=0;
    for(wchar_t c:s) {
        int d=digit(c);
        if(d<0) return -1;
        v=v*10+d;
    }
    return v;
}
bool take(std::wstring_view& s,std::wstring_view p) {
    if(!s.starts_with(p)) return false;
    s.remove_prefix(p.size()); return true;
}
bool drop(std::wstring_view& s,std::wstring_view p) {
    if(!s.ends_with(p)) return false;
    s.remove_suffix(p.size()); return true;
}
}
Command route(std::wstring_view phrase) {
    if(phrase.size()>64) return {};
    std::wstring value(phrase);
    std::erase_if(value,[](wchar_t c){return iswspace(c)!=0;});
    while(!value.empty() && std::wstring_view(L"。！!?.？").find(value.back())!=std::wstring_view::npos)
        value.pop_back();
    std::wstring_view s=value;
    take(s,L"请"); take(s,L"帮我");
    if(s==L"停止" || s==L"停止动作" || s==L"别动") return {Action::Stop};
    if(s==L"静音" || s==L"切换静音" || s==L"开启静音" || s==L"办公室静音") return {Action::Mute};
    if(s==L"查状态" || s==L"电脑状态" || s==L"查看状态" || s==L"查看电脑状态") return {Action::Status};
    if(s==L"查日程" || s==L"下一项日程" || s==L"查看日程") return {Action::Calendar};
    if(s==L"开始番茄钟") return {Action::Timer,1500};
    if(!take(s,L"设置")) if(!take(s,L"定一个")) take(s,L"定个");
    if(take(s,L"倒计时") || drop(s,L"倒计时")) {
        drop(s,L"的");
        int scale=drop(s,L"分钟")?60:drop(s,L"小时")?3600:(drop(s,L"秒钟")||drop(s,L"秒"))?1:0;
        int n=number(s);
        if(n>0 && scale && n*scale<=86400) return {Action::Timer,uint32_t(n*scale)};
    } else if(take(s,L"闹钟") || drop(s,L"闹钟")) {
        drop(s,L"的");
        bool pm=take(s,L"下午") || take(s,L"晚上");
        bool am=!pm && (take(s,L"早上") || take(s,L"上午"));
        auto sep=s.find_first_of(L"点:：");
        if(sep==s.npos) return {};
        int h=number(s.substr(0,sep));
        s.remove_prefix(sep+1); drop(s,L"分");
        int m=s.empty()?0:s==L"半"?30:number(s);
        if(h<0 || h>23 || m<0 || m>59 || ((pm||am) && (h<1 || h>12))) return {};
        if(am || pm) h=h%12+(pm?12:0);
        return {Action::Alarm,uint32_t(h*60+m)};
    }
    return {};
}
Speaker::~Speaker() { cancel(); }
bool Speaker::speak(const std::wstring& text,IUnknown* sink,uint16_t language) {
    cancel();
    if(!sink || text.empty() || FAILED(CoCreateInstance(CLSID_SpVoice,nullptr,CLSCTX_INPROC_SERVER,
                                              IID_ISpVoice,reinterpret_cast<void**>(&voice_)))) return false;
    if(FAILED(voice_->SetOutput(sink,FALSE))) {cancel();return false;}
    // A default voice may be installed yet unable to speak the requested language.
    // Never synthesize a partial or wrong-language response on that fallback.
    wchar_t attr[32]{};
    swprintf_s(attr,L"Language=%x",unsigned(language));
    bool selected=false;
    ISpObjectTokenCategory* voices=nullptr;
    if(SUCCEEDED(CoCreateInstance(CLSID_SpObjectTokenCategory,nullptr,CLSCTX_INPROC_SERVER,
                                  IID_ISpObjectTokenCategory,reinterpret_cast<void**>(&voices)))) {
        IEnumSpObjectTokens* chinese=nullptr;
        if(SUCCEEDED(voices->SetId(SPCAT_VOICES,FALSE)) &&
           SUCCEEDED(voices->EnumTokens(attr,nullptr,&chinese))) {
            ISpObjectToken* token=nullptr;
            if(chinese->Next(1,&token,nullptr)==S_OK) {
                selected=SUCCEEDED(voice_->SetVoice(token));
                token->Release();
            }
            chinese->Release();
        }
        voices->Release();
    }
    if(!selected || FAILED(voice_->Speak(text.c_str(),SPF_ASYNC|SPF_IS_NOT_XML,nullptr))) {cancel();return false;}
    return true;
}
bool Speaker::busy() {
    if(!voice_) return false;
    const auto state=voice_->WaitUntilDone(0);
    if(state==S_FALSE) return true;
    cancel();
    if(FAILED(state)) throw wire::Error("SAPI synthesis failed");
    return false;
}
void Speaker::cancel() {
    if(!voice_) return;
    voice_->Speak(nullptr,SPF_ASYNC|SPF_PURGEBEFORESPEAK,nullptr);
    voice_->Release(); voice_=nullptr;
}
}
