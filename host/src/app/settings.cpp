#include "app/settings.hpp"
#include "app/resource.h"
#include "app/console.hpp"
#include "desktop/desktop.hpp"
#include "desktop/http.hpp"
#include "protocol/transport.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <algorithm>

namespace robot {
namespace {
std::wstring get(HWND wnd,int id) {
    int n=GetWindowTextLengthW(GetDlgItem(wnd,id));
    std::wstring s(size_t(n)+1,L'\0');
    auto len=GetDlgItemTextW(wnd,id,s.data(),n+1);
    s.resize(len);
    return s;
}
void hint(HWND wnd,int id,const wchar_t* value) {
    SendDlgItemMessageW(wnd,id,EM_SETCUEBANNER,FALSE,LPARAM(value));
}
void info(HWND wnd,const wchar_t* msg) {
    MessageBoxW(wnd,msg,L"RobotHost",MB_OK|MB_ICONINFORMATION);
}
bool confirm(HWND wnd,const wchar_t* msg) {
    return MessageBoxW(wnd,msg,L"RobotHost",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES;
}
bool checked(HWND d,int id) {return IsDlgButtonChecked(d,id)==BST_CHECKED;}
void check(HWND d,int id,bool enabled) {CheckDlgButton(d,id,enabled?BST_CHECKED:BST_UNCHECKED);}
struct Editor {
    HICON icon;
    Controller& control;
    desktop::Store& store;
    desktop::Settings data;
    const std::wstring& status;
    // A blank key on an unchanged endpoint preserves the existing vault entry.
    std::string key,voice_key;
    bool voice_changed=false;
    void trial(HWND w) const {
        EnableWindow(GetDlgItem(w,ID_SPEAKER),data.mode==Mode::Home && data.tts && checked(w,IDC_TTS));
    }
    bool key_changed=false,forget=false;
    Editor(HICON i,desktop::Store& db,Controller& controller,const std::wstring& state)
        :icon(i),control(controller),store(db),data(db.settings()),status(state){}
    ~Editor(){wipe(key);wipe(voice_key);}
    bool has_key() const {return key_changed?!key.empty():store.has(data.scope(),"api");}
    bool has_voice_key() const {return voice_changed?!voice_key.empty():store.has(data.scope(),"speech.api");}
    void summary(HWND w) {
        std::wstring label=L"识别  ";
        label+=data.speech.recognize?L"云端":audio::local_recognizer()?L"本地":L"未配置";
        label+=L"    ·    播报  ";
        label+=!checked(w,IDC_TTS) || data.mode!=Mode::Home?L"关闭":data.speech.synthesize?L"云端":L"本地";
        SetDlgItemTextW(w,IDC_VOICE_MODE,label.c_str());
    }
    void load_speech(HWND w) {
        const auto& c=data.speech;
        SetDlgItemTextW(w,IDC_VOICE_INFO,data.office_profile?
            L"办公室  ·  阿里云百炼（北京）  ·  服务商可能留存调用数据":
            L"家庭  ·  阿里云百炼（北京）  ·  服务商可能留存调用数据");
        SetDlgItemTextW(w,IDC_VOICE_HELP,audio::local_recognizer()?
            L"未选的功能由电脑处理。云端失败时不重发，也不转本地。":
            L"轻量包未带本地识别。未选云合成时使用 Windows 语音。");
        check(w,IDC_ASR_ON,c.recognize);
        check(w,IDC_VOICE_ON,c.synthesize);
        EnableWindow(GetDlgItem(w,IDC_VOICE_ON),!data.office_profile);
        hint(w,IDC_WORKSPACE,L"可选，留空使用北京共享域名");
        SetDlgItemTextW(w,IDC_WORKSPACE,wide(c.workspace).c_str());
        SetDlgItemInt(w,IDC_VOICE_CAP,c.monthly_requests,FALSE);
        auto n=store.speech_used(data.scope());
        auto usage=n==UINT_MAX?std::wstring(L"计数异常，已停止请求"):L"本场景已用 "+std::to_wstring(n)+L" 次";
        SetDlgItemTextW(w,IDC_USAGE,usage.c_str());
        hint(w,IDC_VOICE_KEY,has_voice_key()?L"已加密保存，留空不变":L"仅保存在本机，独立于问答密钥");
        EnableWindow(GetDlgItem(w,IDC_VOICE_DROP),has_voice_key());
        SendDlgItemMessageW(w,IDC_VOICE_KEY,EM_SETLIMITTEXT,1024,0);
        SendDlgItemMessageW(w,IDC_WORKSPACE,EM_SETLIMITTEXT,128,0);
    }
    bool save_speech(HWND w) {
        desktop::Speech next;
        bool drop=checked(w,IDC_VOICE_DROP);
        next.recognize=!drop && checked(w,IDC_ASR_ON);
        next.synthesize=!drop && !data.office_profile && checked(w,IDC_VOICE_ON);
        next.workspace=drop?"":narrow(get(w,IDC_WORKSPACE));
        BOOL parsed{};
        next.monthly_requests=GetDlgItemInt(w,IDC_VOICE_CAP,&parsed,FALSE);
        if(drop) next.monthly_requests=data.speech.monthly_requests;
        if(!drop && (!parsed || !next.monthly_requests || next.monthly_requests>1000000)) {
            info(w,L"请输入 1 至 1000000 之间的每月请求次数。");return false;
        }
        if(!desktop::valid_workspace(next.workspace)) {
            info(w,L"只填北京业务空间 ID（小写字母、数字或短横线），不要填写网址。使用共享域名请留空。");return false;
        }
        auto s=get(w,IDC_VOICE_KEY);
        struct Scrub {
            std::wstring& s;
            ~Scrub(){if(!s.empty()) SecureZeroMemory(s.data(),s.size()*sizeof(wchar_t));}
        } scrub{s};
        if(!s.empty() && (drop || std::any_of(s.begin(),s.end(),[](wchar_t ch){return ch<33 || ch>126;}))) {
            info(w,L"密钥不能含空格或中文字符。删除密钥前请清空输入框。");return false;
        }
        if(s.empty() && !drop && has_voice_key() && data.speech.workspace!=next.workspace) {
            info(w,L"更换业务空间时请重新填写密钥，或删除原密钥。");return false;
        }
        if((next.recognize || next.synthesize) && s.empty() && !has_voice_key()) {
            info(w,L"请先填写北京地域的百炼 API 密钥。启用后可能产生费用。");return false;
        }
        if(drop || !s.empty()) {
            wipe(voice_key);voice_changed=true;
            if(!drop) voice_key=narrow(s);
        }
        data.speech=std::move(next);
        return true;
    }
    void load_cloud(HWND w) {
        auto& c=data.cloud;
        check(w,IDC_CLOUD_ON,c.enabled);
        SetDlgItemTextW(w,IDC_ENDPOINT,c.endpoint.c_str());
        SetDlgItemTextW(w,IDC_MODEL,wide(c.model).c_str());
        if(c.monthly_cents) SetDlgItemInt(w,IDC_CAP,c.monthly_cents,FALSE);
        if(c.per_request_cents) SetDlgItemInt(w,IDC_RESERVE,c.per_request_cents,FALSE);
        hint(w,IDC_ENDPOINT,L"https://…/v1/chat/completions");
        hint(w,IDC_API,has_key()?L"已加密保存，留空不变":L"仅保存在本机");
        EnableWindow(GetDlgItem(w,IDC_REMOVE),has_key());
        SendDlgItemMessageW(w,IDC_API,EM_SETLIMITTEXT,1024,0);
    }
    bool save_cloud(HWND w) {
        desktop::Cloud c;
        c.enabled=checked(w,IDC_CLOUD_ON); c.endpoint=get(w,IDC_ENDPOINT);
        c.model=narrow(get(w,IDC_MODEL));
        c.monthly_cents=GetDlgItemInt(w,IDC_CAP,nullptr,FALSE);
        c.per_request_cents=GetDlgItemInt(w,IDC_RESERVE,nullptr,FALSE);
        bool remove=checked(w,IDC_REMOVE);
        std::wstring secret=get(w,IDC_API);
        struct Scrub {
            std::wstring& s;
            ~Scrub(){if(!s.empty())SecureZeroMemory(s.data(),s.size()*sizeof(wchar_t));}
        } scrub{secret};
        if(!secret.empty() && (remove || std::any_of(secret.begin(),secret.end(),[](wchar_t x){return x<33||x>126;}))) {
            info(w,L"密钥只允许可见 ASCII 字符，不能同时选择删除。"); return false;
        }
        if(!remove && has_key() && secret.empty() && c.endpoint!=data.cloud.endpoint) {
            info(w,L"更换接口地址时请重新填写密钥，或删除原有密钥。");return false;
        }
        if(c.enabled && (!desktop::safe_url(c.endpoint) || c.model.empty() || c.model.size()>128 ||
           !c.per_request_cents || c.per_request_cents>c.monthly_cents || remove ||
           (secret.empty() && !has_key()))) {
            info(w,L"请填写完整的 HTTPS 地址、模型、密钥和正数费用。单次预扣不能超过每月上限。");
            return false;
        }
        if(remove || !secret.empty()) {
            wipe(key); key_changed=true;
            if(!remove) key=narrow(secret);
        }
        data.cloud=std::move(c); return true;
    }
    void init(HWND w) {
        SendMessageW(w,WM_SETICON,ICON_SMALL,LPARAM(icon));
        SendDlgItemMessageW(w,IDC_COM,EM_SETCUEBANNER,TRUE,LPARAM(L"例如 3"));
        auto label=std::wstring(data.office_profile?L"办公室":L"家庭")+L"   ·   "+status;
        SetDlgItemTextW(w,IDC_PROFILE,label.c_str());
        if(data.com) SetDlgItemInt(w,IDC_COM,UINT(data.com),FALSE);
        else SetDlgItemTextW(w,IDC_COM,L"");
        SetDlgItemTextW(w,IDC_IP,wide(data.ip).c_str());
        SetDlgItemInt(w,IDC_PORT,data.port,FALSE);
        SetDlgItemTextW(w,IDC_ICS,data.calendar.c_str());
        SetDlgItemTextW(w,IDC_WEATHER,data.weather_url.c_str());
        check(w,IDC_TTS,data.tts);summary(w);trial(w);
        EnableWindow(GetDlgItem(w,IDC_TTS),!data.office_profile);
        EnableWindow(GetDlgItem(w,IDC_ENROLL),data.mode==Mode::Home);
        EnableWindow(GetDlgItem(w,IDC_FORGET),store.has(data.scope(),"owner"));
        hint(w,IDC_IP,L"设备的局域网 IPv4 地址");
        hint(w,IDC_ICS,L"本地 .ics 文件");
        hint(w,IDC_WEATHER,L"可选 HTTPS 接口，返回 current.temperature_2m");
        SendDlgItemMessageW(w,IDC_IP,EM_SETLIMITTEXT,15,0);
        SendDlgItemMessageW(w,IDC_COM,EM_SETLIMITTEXT,4,0);
        SendDlgItemMessageW(w,IDC_PORT,EM_SETLIMITTEXT,5,0);
    }
    void browse(HWND w) {
        wchar_t file[4096]{};
        OPENFILENAMEW p{}; p.lStructSize=sizeof(p);p.hwndOwner=w;
        p.lpstrFilter=L"iCalendar (*.ics)\0*.ics\0\0";
        p.lpstrFile=file;p.nMaxFile=DWORD(std::size(file));
        p.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_DONTADDTORECENT;
        if(GetOpenFileNameW(&p)) SetDlgItemTextW(w,IDC_ICS,file);
    }
    bool commit(HWND w,int button) {
        const auto live=store.settings();
        if(live.mode!=data.mode || live.scope()!=data.scope()) {
            info(w,L"场景已经切换，未保存旧设置。请取消并重新打开控制台。");
            return false;
        }
        data.com=int(GetDlgItemInt(w,IDC_COM,nullptr,FALSE));
        data.ip=narrow(get(w,IDC_IP));
        auto port=GetDlgItemInt(w,IDC_PORT,nullptr,FALSE);
        if(data.com>4096 || (button==IDC_PAIR && !data.com) || !port || port>65535 ||
           (!data.ip.empty()&&!wire::valid_ipv4(data.ip))) {
            console::reveal(w,data.com>4096 || (button==IDC_PAIR && !data.com)?IDC_COM:!port || port>65535?IDC_PORT:IDC_IP);
            info(w,L"请检查串口编号（1–4096）、IPv4 地址和端口（1–65535）。USB 配对需要串口。");return false;
        }
        data.port=uint16_t(port);
        data.calendar=get(w,IDC_ICS);
        if(!data.calendar.empty()) {
            try {(void)desktop::read_calendar(data.calendar);}
            catch(...) {console::reveal(w,IDC_ICS);info(w,L"请选用本机磁盘上不超过 2 MiB 的 .ics 文件。");return false;}
        }
        data.weather_url=get(w,IDC_WEATHER);
        if(!data.weather_url.empty() && !desktop::safe_url(data.weather_url)) {
            console::reveal(w,IDC_WEATHER);info(w,L"天气服务请填写 HTTPS 地址，留空即可关闭。");return false;
        }
        data.tts=checked(w,IDC_TTS);
        if(button==IDC_ENROLL && !confirm(w,L"请确保镜头前只有主人。保存设置后，将在 45 秒内登记一份加密人脸特征。继续吗？"))
            return false;
        if(button==IDC_PAIR && store.has(0,"peer") &&
           !confirm(w,L"配对完成后会替换本机原有的设备绑定。继续吗？")) return false;
        store.save(data,key_changed ? std::optional<std::string_view>(key) : std::nullopt,
                   voice_changed ? std::optional<std::string_view>(voice_key) : std::nullopt);
        if(forget) store.erase(data.scope(),"owner");
        return true;
    }
};
Editor* self(HWND w,UINT msg,LPARAM value) {
    if(msg==WM_INITDIALOG) SetWindowLongPtrW(w,DWLP_USER,value);
    return reinterpret_cast<Editor*>(GetWindowLongPtrW(w,DWLP_USER));
}
INT_PTR CALLBACK cloud_proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) try {
    auto editor=self(w,msg,lp);
    if(!editor) return FALSE;
    if(msg==WM_INITDIALOG) {editor->load_cloud(w);console::attach(w,IDD_CLOUD,editor->data,editor->status);return TRUE;}
    if(msg==WM_COMMAND) {
        if(LOWORD(wp)==IDCANCEL) {EndDialog(w,IDCANCEL);return TRUE;}
        if(LOWORD(wp)==IDOK) {if(editor->save_cloud(w)) EndDialog(w,IDOK);return TRUE;}
    }
    return FALSE;
} catch(...) {info(w,L"无法读取云端配置。");return TRUE;}
INT_PTR CALLBACK speech_proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) try {
    auto editor=self(w,msg,lp);
    if(!editor) return FALSE;
    if(msg==WM_INITDIALOG) {editor->load_speech(w);console::attach(w,IDD_SPEECH,editor->data,editor->status);return TRUE;}
    if(msg==WM_COMMAND) {
        switch(LOWORD(wp)) {
        case IDCANCEL:SetDlgItemTextW(w,IDC_VOICE_KEY,L"");EndDialog(w,IDCANCEL);return TRUE;
        case IDOK:
            if(editor->save_speech(w)) {SetDlgItemTextW(w,IDC_VOICE_KEY,L"");EndDialog(w,IDOK);}
            return TRUE;
        }
    }
    return FALSE;
} catch(...) {info(w,L"无法读取云端语音配置。");return TRUE;}
INT_PTR CALLBACK wifi_proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) try {
    auto editor=self(w,msg,lp);
    if(!editor)return FALSE;
    if(msg==WM_INITDIALOG) {
        for(auto label:{L"网络 1（优先）",L"网络 2（备用）"})
            SendDlgItemMessageW(w,IDC_SLOT,CB_ADDSTRING,0,LPARAM(label));
        SendDlgItemMessageW(w,IDC_SLOT,CB_SETCURSEL,0,0);
        hint(w,IDC_SSID,L"最多 32 个 UTF-8 字节");
        hint(w,IDC_PASSPHRASE,L"8–63 个可打印 ASCII 字符");
        console::attach(w,IDD_WIFI,editor->data,editor->status);
        return TRUE;
    }
    if(msg!=WM_COMMAND)return FALSE;
    if(LOWORD(wp)==IDCANCEL) {
        SetDlgItemTextW(w,IDC_PASSPHRASE,L""); EndDialog(w,IDCANCEL);return TRUE;
    }
    if(LOWORD(wp)!=IDOK)return FALSE;
    const auto slot=SendDlgItemMessageW(w,IDC_SLOT,CB_GETCURSEL,0,0);
    auto ssid=narrow(get(w,IDC_SSID));
    auto secret=get(w,IDC_PASSPHRASE);
    struct Scrub {
        std::wstring& wide; std::string pass;
        ~Scrub(){SecureZeroMemory(wide.data(),wide.size()*sizeof(wchar_t));wipe(pass);}
    } scrub{secret,{}};
    if(secret.size()>63 || std::any_of(secret.begin(),secret.end(),[](wchar_t c){return c<32 || c>126;})) {
        info(w,L"密码须为 8–63 个可打印 ASCII 字符。");return TRUE;
    }
    scrub.pass.assign(secret.begin(),secret.end());
    auto record=std::make_unique<provisioning::Profile>();
    if(!record->assign(uint8_t(slot),ssid,scrub.pass)) {
        info(w,L"网络名称须为 1–32 个 UTF-8 字节，密码须为 8–63 个可打印 ASCII 字符。");
        return TRUE;
    }
    SetDlgItemTextW(w,IDC_PASSPHRASE,L"");
    editor->control.provision(std::move(record));
    EndDialog(w,IDOK);
    return TRUE;
} catch(...) {info(w,L"网络信息无效，未发送。");return TRUE;}
INT_PTR CALLBACK settings_proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) try {
    auto editor=self(w,msg,lp);
    if(!editor) return FALSE;
    if(msg==WM_INITDIALOG) {
        editor->init(w);console::attach(w,IDD_SETTINGS,editor->data,editor->status);
        SetPropW(GetParent(w),L"RobotHost.Editor",w);
        return TRUE;
    }
    if(msg==WM_DESTROY)RemovePropW(GetParent(w),L"RobotHost.Editor");
    if(msg!=WM_COMMAND) return FALSE;
    switch(LOWORD(wp)) {
    case IDCANCEL:EndDialog(w,IDCANCEL);break;
    case ID_WEB:PostMessageW(GetParent(w),WM_COMMAND,ID_WEB,0);break;
    case IDC_BROWSE:editor->browse(w);break;
    case IDC_WIFI:
        DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_WIFI),w,wifi_proc,LPARAM(editor));
        break;
    case ID_SPEAKER:
        if(IsWindowEnabled(GetDlgItem(w,ID_SPEAKER)))
            PostMessageW(GetParent(w),WM_COMMAND,ID_SPEAKER,0);
        break;
    case IDC_TTS:editor->summary(w);editor->trial(w);break;
    case IDC_SPEECH:
        if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_SPEECH),w,speech_proc,LPARAM(editor))==IDOK)console::changed(w);
        editor->summary(w);break;
    case IDC_CLOUD:
        if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_CLOUD),w,cloud_proc,LPARAM(editor))==IDOK)console::changed(w);
        break;
    case IDC_FORGET:
        if(confirm(w,L"保存设置时删除当前场景的主人特征吗？")) {
            editor->forget=true;console::changed(w);
            EnableWindow(GetDlgItem(w,IDC_FORGET),FALSE);
        }
        break;
    case IDC_PAIR:case IDC_ENROLL:case IDOK:
        if(editor->commit(w,LOWORD(wp))) EndDialog(w,LOWORD(wp));
        break;
    default:return FALSE;
    }
    return TRUE;
} catch(...) {info(w,L"保存未完成，请检查本地配置和数据目录权限。");return TRUE;}
}
HWND editor_window(HWND parent) {
    return static_cast<HWND>(GetPropW(parent,L"RobotHost.Editor"));
}
void sync_editor(HWND dialog) {
    auto* editor=self(dialog,0,0);
    if(!editor || console::dirty(dialog))return;
    editor->data=editor->store.settings();
    editor->init(dialog);
    console::synced(dialog);
}
void settings_dialog(HWND parent,HICON icon,desktop::Store& db,Controller& control,const std::wstring& status) {
    for(;;) {
        Editor edit(icon,db,control,status);
        auto result=DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_SETTINGS),parent,settings_proc,LPARAM(&edit));
        if(result==-1) throw std::runtime_error("settings dialog unavailable");
        if(result==IDCANCEL || result==0) return;
        if(result==ID_EXIT){PostMessageW(parent,WM_CLOSE,0,0);return;}
        if(result>=ID_HOME && result<=ID_MEETING) {
            db.set_mode(Mode(result-ID_HOME));
            control.post(Action::Reload);
            continue;
        }
        control.post(Action::Reload);
        if(result==IDC_PAIR) control.post(Action::Pair);
        if(result==IDC_ENROLL) control.post(Action::Enroll);
        return;
    }
}
}
