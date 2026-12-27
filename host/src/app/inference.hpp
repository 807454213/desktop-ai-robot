#pragma once
#include "desktop/store.hpp"
#include "behavior/state.hpp"
#include "audio/audio.hpp"
#include <condition_variable>
#include <deque>
#include <thread>
#include <atomic>

namespace robot {
struct Prediction {
    enum class Kind { Image, Transcript, AudioFailure, ImageFailure } kind;
    Millis at;
    vision::Result image{};
    std::string text;
    Target pose{};
};
class Inference {
    struct Job {
        enum class Kind { Image, Begin, Samples, Finish } kind;
        Millis at{};
        wire::Bytes bytes;
        bool identify{},enroll{};
        std::optional<vision::Embedding> owner;
        Target pose{};
    };
    desktop::Store& store_;
    vision::Engine vision_;
    audio::Transcriber asr_;
    std::mutex mutex_;
    std::condition_variable wake_;
    uint64_t epoch_{};
    bool stopping_{},reset_{},accept_audio_{};
    std::optional<Job> image_;
    // A PCM packet has no owner embedding, image options or pose.
    struct AudioJob {
        Job::Kind kind;
        Millis at;
        wire::Bytes bytes;
    };
    std::deque<AudioJob> audio_;
    bool starting_{};
    std::deque<Prediction> ready_;
    std::thread worker_;
    void run();
    void publish(uint64_t epoch, Prediction result);
public:
    Inference(vision::Runtime& ort,const fs::path& models,desktop::Store&);
    ~Inference();
    Inference(const Inference&)=delete;
    void image(Millis at,wire::Bytes jpeg,bool identify,bool enroll,const std::optional<vision::Embedding>& owner,Target pose={});
    void begin(Millis at);
    bool samples(Millis at,wire::Bytes pcm);
    void end(Millis at);
    void reset();
    bool identifying() const { return vision_.comparing(); }
    std::deque<Prediction> take();
};
}
