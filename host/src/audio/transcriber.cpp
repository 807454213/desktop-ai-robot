#include "audio/audio.hpp"
#include <sherpa-onnx/c-api/c-api.h>
#include <algorithm>
#include <bit>

namespace robot::audio {
namespace {
constexpr int rate=16000;
constexpr int sample_limit=15*rate;
constexpr auto asr_dir=L"sherpa-onnx-streaming-zipformer-zh-14M-2023-02-23";
constexpr auto asr_dll=L"sherpa-onnx-c-api.dll";
struct Library {
    HMODULE handle{};
    Library() {
        const auto full=executable_dir()/asr_dll;
        handle=LoadLibraryExW(full.c_str(),nullptr,LOAD_LIBRARY_SEARCH_APPLICATION_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!handle) throw std::runtime_error("offline recognizer unavailable");
    }
    ~Library() {FreeLibrary(handle);}
    Library(const Library&)=delete;
    template<class T> T symbol(const char* name) const {
        auto p=GetProcAddress(handle,name);
        if(!p) throw std::runtime_error("incompatible offline recognizer");
        return std::bit_cast<T>(p);
    }
};
struct Api {
    Library dll;
#define BIND(name) decltype(&SherpaOnnx##name) name=dll.symbol<decltype(&SherpaOnnx##name)>("SherpaOnnx" #name)
    BIND(CreateOnlineRecognizer);
    BIND(DestroyOnlineRecognizer);
    BIND(CreateOnlineStream);
    BIND(DestroyOnlineStream);
    BIND(IsOnlineStreamReady);
    BIND(DecodeOnlineStream);
    BIND(OnlineStreamAcceptWaveform);
    BIND(OnlineStreamInputFinished);
    BIND(GetOnlineStreamResult);
    BIND(DestroyOnlineRecognizerResult);
#undef BIND
};
using Model=std::unique_ptr<const SherpaOnnxOnlineRecognizer,decltype(&SherpaOnnxDestroyOnlineRecognizer)>;
using Stream=std::unique_ptr<const SherpaOnnxOnlineStream,decltype(&SherpaOnnxDestroyOnlineStream)>;
}
bool local_recognizer() try {
#ifdef ROBOT_SINGLE
    return false;
#else
    auto root=executable_dir();
    return fs::is_regular_file(root/asr_dll) && fs::is_regular_file(root/L"models"/asr_dir/L"tokens.txt");
#endif
} catch(...) {return false;}
struct Transcriber::Impl {
    fs::path dir;
    std::unique_ptr<Api> api;
    Model model{nullptr,nullptr};
    Stream stream{nullptr,nullptr};
    int samples{};
    Millis start{},last{};
    explicit Impl(const fs::path& path):dir(path/asr_dir){}
    void load() {
        if(model) return;
        auto path=[&](const wchar_t* name) {
            auto p=dir/name;
            if(!fs::is_regular_file(p)) throw std::runtime_error("missing Zipformer file");
            return narrow(p.native());
        };
        auto encoder=path(L"encoder-epoch-99-avg-1.int8.onnx");
        auto decoder=path(L"decoder-epoch-99-avg-1.onnx");
        auto joiner=path(L"joiner-epoch-99-avg-1.int8.onnx");
        auto tokens=path(L"tokens.txt");
        SherpaOnnxOnlineRecognizerConfig cfg{};
        cfg.feat_config.sample_rate=rate;
        cfg.feat_config.feature_dim=80;
        auto& m=cfg.model_config;
        m.transducer.encoder=encoder.c_str();
        m.transducer.decoder=decoder.c_str();
        m.transducer.joiner=joiner.c_str();
        m.tokens=tokens.c_str();
        m.provider="cpu";
        m.model_type="zipformer";
        m.num_threads=1;
        cfg.decoding_method="greedy_search";
        if(!api) api=std::make_unique<Api>();
        model=Model(api->CreateOnlineRecognizer(&cfg),api->DestroyOnlineRecognizer);
        if(!model) throw std::runtime_error("Zipformer creation failed");
    }
    void drain() {
        while(api->IsOnlineStreamReady(model.get(),stream.get()))
            api->DecodeOnlineStream(model.get(),stream.get());
    }
};
Transcriber::Transcriber(const fs::path& models):impl_(std::make_unique<Impl>(models)){}
Transcriber::~Transcriber()=default;
bool Transcriber::loaded() const { return bool(impl_->model); }
bool Transcriber::streaming() const { return bool(impl_->stream); }
void Transcriber::begin(Millis now) {
    auto& s=*impl_;
    s.load();
    s.stream=Stream(s.api->CreateOnlineStream(s.model.get()),s.api->DestroyOnlineStream);
    if(!s.stream) throw std::runtime_error("cannot create audio stream");
    s.start=s.last=now; s.samples=0;
}
bool Transcriber::feed(wire::View pcm, Millis now) {
    if(pcm.size()!=wire::pcm_size || !streaming()) throw std::invalid_argument("unexpected PCM");
    auto& s=*impl_;
    if(s.samples>=sample_limit || now-s.start>=15000) return true;
    std::array<float,wire::pcm_size/2> f{};
    if(!s.samples) {
        // The firmware RMS gate removes leading silence. Supply 80 ms of
        // local zero context once; never cache pre-press audio or extend the
        // 15 s input limit. Empty captures still skip recognition entirely.
        static_assert(4*f.size()==rate*80/1000);
        for(int i=0;i<4;++i)
            s.api->OnlineStreamAcceptWaveform(s.stream.get(),rate,f.data(),int(f.size()));
    }
    for(size_t i=0;i<f.size();++i) f[i]=int16_t(wire::le16(pcm,i*2))/32768.f;
    s.api->OnlineStreamAcceptWaveform(s.stream.get(),rate,f.data(),int(f.size()));
    s.samples+=int(f.size()); s.last=now;
    s.drain();
    return s.samples>=sample_limit;
}
std::string Transcriber::finish(Millis now) {
    if(!streaming()) return {};
    auto& s=*impl_;
    std::string text;
    if(s.samples) {
        // Flush Zipformer right context; the padding is not microphone input.
        std::array<float,rate*4/10> silence{};
        s.api->OnlineStreamAcceptWaveform(s.stream.get(),rate,silence.data(),int(silence.size()));
        s.api->OnlineStreamInputFinished(s.stream.get());
        s.drain();
        std::unique_ptr<const SherpaOnnxOnlineRecognizerResult,decltype(&SherpaOnnxDestroyOnlineRecognizerResult)>
            r(s.api->GetOnlineStreamResult(s.model.get(),s.stream.get()),s.api->DestroyOnlineRecognizerResult);
        if(r && r->text) text=r->text;
    }
    s.stream.reset();
    // Return transient decoder buffers at the utterance boundary, never per PCM frame.
    HEAP_OPTIMIZE_RESOURCES_INFORMATION info{HEAP_OPTIMIZE_RESOURCES_CURRENT_VERSION,0};
    HeapSetInformation(nullptr,HeapOptimizeResources,&info,sizeof(info));
    s.last=now;
    return text;
}
void Transcriber::unload() {
    impl_->stream.reset();
    impl_->model.reset();
    impl_->api.reset();
}
void Transcriber::transcription_finished(Millis now) { if(loaded() && !streaming()) impl_->last=now; }
Millis Transcriber::expires_at() const {return !streaming() && loaded()?impl_->last+30000:0;}
void Transcriber::expire(Millis now) {
    auto due=expires_at();
    if(due && now>=due) unload();
}
}
