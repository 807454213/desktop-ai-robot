#include "audio/playback.hpp"
#include <sapi.h>
#include <algorithm>
#include <cmath>

namespace robot::audio {
using Microsoft::WRL::ComPtr;
using namespace wire;

bool Playback::start(std::wstring text,Millis now) {
    if (active() || text.empty() || stream_==UINT16_MAX) return false;
    // Limit synthesis work as well as the final PCM length. Full text remains on screen.
    if (text.size()>90) {
        text.resize(89);
        if (IS_HIGH_SURROGATE(text.back())) text.pop_back();
        text+=L"…";
    }
    ComPtr<ISpStream> stream;
    WAVEFORMATEX format{WAVE_FORMAT_PCM,1,16000,32000,2,16,0};
    if (FAILED(CreateStreamOnHGlobal(nullptr,TRUE,&bytes_)) ||
        FAILED(CoCreateInstance(CLSID_SpStream,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&stream))) ||
        FAILED(stream->SetBaseStream(bytes_.Get(),SPDFID_WaveFormatEx,&format)) ||
        !voice_.speak(text,stream.Get())) {
        cancel(); return false;
    }
    ++stream_; deadline_=now+10000;
    return true;
}
bool Playback::extract() {
    STATSTG st{};
    if (!bytes_ || FAILED(bytes_->Stat(&st,STATFLAG_NONAME))) return false;
    const auto n=st.cbSize.QuadPart;
    if (!n || n%2 || n>pcm_size*play_limit || FAILED(bytes_->Seek({},STREAM_SEEK_SET,nullptr))) return false;
    pcm_.reserve((size_t(n)+pcm_size-1)/pcm_size*pcm_size);
    pcm_.resize(size_t(n));
    ULONG got=0;
    if (FAILED(bytes_->Read(pcm_.data(),ULONG(n),&got)) || got!=n) return false;
    bytes_.Reset();
    return prepare(size_t(n));
}
bool Playback::start_pcm(Bytes samples,Millis now) {
    if(active() || stream_==UINT16_MAX || samples.empty() || samples.size()%2 || samples.size()>pcm_size*play_limit) {
        if(!samples.empty()) SecureZeroMemory(samples.data(),samples.size());
        return false;
    }
    pcm_=std::move(samples);
    if(!prepare(pcm_.size())) { cancel();return false; }
    ++stream_; deadline_=now+1400;
    return true;
}
bool Playback::prepare(size_t n) {
    count_=uint16_t((n+pcm_size-1)/pcm_size);
    pcm_.resize(size_t(count_)*pcm_size,0);
    // Both SAPI and cloud PCM. Ignore silent 20 ms frames in the gain estimate,
    // but keep every frame on the wire so pauses and the end timestamp survive.
    auto sample=[&](size_t i) { return int(int16_t(le16(pcm_,2*i))); };
    double energy=0;
    size_t voiced=0;
    for (size_t pos=0;pos<n/2;pos+=pcm_size/2) {
        const auto end=std::min(pos+pcm_size/2,n/2);
        double block=0;
        for (auto i=pos;i<end;++i) {
            double s=sample(i);
            block+=s*s;
        }
        if (block>=(end-pos)*256.0*256.0) {
            energy+=block;
            voiced+=end-pos;
        }
    }
    if (!voiced) return false;
    const double gain=std::min(6.0,10800.0/std::sqrt(energy/voiced));
    for (size_t i=0;i<n/2;++i) {
        // Unit slope through the knee, asymptotic ceiling of 30000. Never wrap S16.
        const double x=sample(i)*gain;
        const double over=std::abs(x)-17000.0;
        const double y=over>0 ? std::copysign(17000.0+13000.0*over/(13000.0+over),x) : x;
        const auto ramp=std::min<size_t>({80,i,n/2-1-i});
        put16(pcm_,2*i,uint16_t(std::lround(y*(double(ramp)/80.0))));
    }
    return true;
}
std::optional<Bytes> Playback::next(Millis now) {
    if (!active()) return {};
    if (now>=deadline_) throw Error("playback timeout");
    if (bytes_) {
        if (voice_.busy()) return {};
        if (!extract()) throw Error("no synthesized PCM");
        deadline_=now+1400;
    }
    if (sent_==count_ || unsigned(sent_-consumed_)>=play_window) return {};
    Bytes b(4+pcm_size);
    put16(b,0,stream_);
    put16(b,2,uint16_t(sent_|(sent_+1==count_?play_last:0)));
    std::copy_n(pcm_.begin()+sent_*pcm_size,pcm_size,b.begin()+4);
    ++sent_;
    return b;
}
Playback::Result Playback::progress(View data,Millis now) {
    if (!active() || data.size()!=4 || le16(data,0)!=stream_) return Result::Idle;
    const auto value=le16(data,2);
    if (value==play_failed) { cancel(); return Result::Failed; }
    if (value==play_done) {
        if (!count_ || sent_!=count_) throw Error("early playback completion");
        cancel(); return Result::Done;
    }
    if (value>sent_) throw Error("invalid speaker credit");
    if (value>consumed_) { consumed_=value; deadline_=now+1200; }
    return Result::Busy;
}
Bytes Playback::abort_packet() const {
    if (!active() || !sent_) return {};
    Bytes b(4);
    put16(b,0,stream_); put16(b,2,play_cancel);
    return b;
}
void Playback::cancel() {
    voice_.cancel();
    bytes_.Reset();
    if (!pcm_.empty()) SecureZeroMemory(pcm_.data(),pcm_.size());
    Bytes().swap(pcm_);
    sent_=consumed_=count_=0; deadline_=0;
}
}
