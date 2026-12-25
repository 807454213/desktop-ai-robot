#include "support.hpp"
#include "audio/audio.hpp"
#include <sapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>

using Microsoft::WRL::ComPtr;
using namespace robot;
int main() try {
    ComInit com;
    ComPtr<ISpObjectTokenCategory> category;
    CHECK(SUCCEEDED(CoCreateInstance(CLSID_SpObjectTokenCategory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&category))));
    CHECK(SUCCEEDED(category->SetId(SPCAT_VOICES,FALSE)));
    ComPtr<IEnumSpObjectTokens> tokens;
    CHECK(SUCCEEDED(category->EnumTokens(L"Language=804",nullptr,&tokens)));
    ULONG count{};
    CHECK(SUCCEEDED(tokens->GetCount(&count)));
    if(!count) {std::cout<<"No installed zh-CN SAPI voice\n";return 77;}
    ComPtr<IStream> bytes;
    CHECK(SUCCEEDED(CreateStreamOnHGlobal(nullptr,TRUE,&bytes)));
    ComPtr<ISpStream> stream;
    CHECK(SUCCEEDED(CoCreateInstance(CLSID_SpStream,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&stream))));
    WAVEFORMATEX fmt{1,1,22050,44100,2,16,0};
    CHECK(SUCCEEDED(stream->SetBaseStream(bytes.Get(),SPDFID_WaveFormatEx,&fmt)));
    audio::Speaker speaker;
    CHECK(!speaker.speak(L"不要在电脑上播放",nullptr));
    CHECK(!speaker.speak(L"缺少匹配音色",stream.Get(),0xffff));
    STATSTG empty{};
    CHECK(!speaker.busy() && SUCCEEDED(bytes->Stat(&empty,STATFLAG_NONAME)) && !empty.cbSize.QuadPart);
    CHECK(speaker.speak(L"倒计时已设置",stream.Get()));
    auto deadline=now_ms()+10000;
    while(speaker.busy()) {CHECK(now_ms()<deadline);Sleep(10);}
    STATSTG stat{};
    CHECK(SUCCEEDED(bytes->Stat(&stat,STATFLAG_NONAME)));
    auto len=stat.cbSize.QuadPart;
    CHECK(len>8000 && len<512000 && len%2==0);
    CHECK(SUCCEEDED(bytes->Seek({},STREAM_SEEK_SET,nullptr)));
    std::vector<int16_t> pcm(len/2);
    ULONG got=0;
    CHECK(SUCCEEDED(bytes->Read(pcm.data(),ULONG(len),&got)) && got==len);
    CHECK(std::count_if(pcm.begin(),pcm.end(),[](int16_t v){return std::abs(int(v))>200;})>500);
    CHECK(speaker.speak(L"这段语音会被立即取消。",stream.Get()));
    speaker.cancel();CHECK(!speaker.busy());
    std::cout<<"null sink + unavailable language rejected, zh-CN SAPI to memory, "<<len<<" PCM bytes; purge OK\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
