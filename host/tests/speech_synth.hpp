#pragma once
#include "audio/audio.hpp"
#include <sapi.h>
#include <wrl/client.h>

namespace robot::test {
using Microsoft::WRL::ComPtr;
// Generate fixed non-private reference speech outside the measured RobotHost process.
inline wire::Bytes synth(const wchar_t* text,DWORD rate) {
    ComPtr<IStream> bytes;
    ComPtr<ISpStream> stream;
    CHECK(SUCCEEDED(CreateStreamOnHGlobal(nullptr,TRUE,&bytes)));
    CHECK(SUCCEEDED(CoCreateInstance(CLSID_SpStream,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&stream))));
    WAVEFORMATEX fmt{1,1,rate,rate*2,2,16,0};
    CHECK(SUCCEEDED(stream->SetBaseStream(bytes.Get(),SPDFID_WaveFormatEx,&fmt)));
    audio::Speaker voice;
    CHECK(voice.speak(text,stream.Get()));
    auto end=now_ms()+9000;
    while(voice.busy()) {CHECK(now_ms()<end);Sleep(4);}
    STATSTG st{};
    CHECK(SUCCEEDED(bytes->Stat(&st,STATFLAG_NONAME)));
    auto len=st.cbSize.QuadPart;
    CHECK(len>8000 && len<450000 && !(len%2));
    CHECK(SUCCEEDED(bytes->Seek({},STREAM_SEEK_SET,nullptr)));
    wire::Bytes data(size_t(len),0);ULONG read{};
    CHECK(SUCCEEDED(bytes->Read(data.data(),ULONG(len),&read)) && read==len);
    return data;
}
}
