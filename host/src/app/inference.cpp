#include "app/inference.hpp"
#include <utility>

namespace robot {
Inference::Inference(vision::Runtime& ort,const fs::path& models,desktop::Store& db):
    store_(db),vision_(ort,models),asr_(models),worker_([this]{run();}){}
Inference::~Inference() {
    {std::scoped_lock lock(mutex_); stopping_=true;}
    wake_.notify_one();
    worker_.join();
}
void Inference::image(Millis at,wire::Bytes jpeg,bool identify,bool enroll,
                      const std::optional<vision::Embedding>& owner,Target pose) {
    std::scoped_lock lock(mutex_);
    if(accept_audio_) return;
    image_=Job{Job::Kind::Image,at,std::move(jpeg),identify,enroll,owner,pose}; // newest only
    wake_.notify_one();
}
void Inference::begin(Millis at) {
    std::scoped_lock lock(mutex_);
    ++epoch_; // discard in-flight video, including enrollment
    image_.reset(); ready_.clear(); audio_.clear();
    starting_=accept_audio_=true;
    audio_.push_back({Job::Kind::Begin,at});
    wake_.notify_one();
}
bool Inference::samples(Millis at,wire::Bytes pcm) {
    std::scoped_lock lock(mutex_);
    if(!accept_audio_) return true;
    // The optional model loads on the same worker. Tolerate 5 s of cold start,
    // without allocating a buffer at idle. Never splice missing words.
    if(audio_.size()>=(starting_?250u:100u)) return false;
    audio_.push_back({Job::Kind::Samples,at,std::move(pcm)});
    wake_.notify_one();
    return true;
}
void Inference::end(Millis at) {
    std::scoped_lock lock(mutex_);
    if(!accept_audio_) return;
    accept_audio_=false;
    audio_.push_back({Job::Kind::Finish,at});
    wake_.notify_one();
}
void Inference::reset() {
    std::scoped_lock lock(mutex_);
    ++epoch_; reset_=true; accept_audio_=false;
    image_.reset(); audio_.clear(); ready_.clear();
    wake_.notify_one();
}
std::deque<Prediction> Inference::take() {
    std::scoped_lock lock(mutex_);
    return std::exchange(ready_,{});
}
void Inference::publish(uint64_t epoch,Prediction result) {
    std::scoped_lock lock(mutex_);
    if(epoch!=epoch_ || stopping_) return;
    if(result.kind==Prediction::Kind::Transcript || result.kind==Prediction::Kind::AudioFailure) {
        audio_.clear(); accept_audio_=false;
    }
    if(ready_.size()>=3) ready_.pop_front();
    ready_.push_back(std::move(result));
}
void Inference::run() {
    using K=Job::Kind;
    using R=Prediction::Kind;
    SetThreadDescription(GetCurrentThread(),L"RobotHost inference");
    eco(true);
    bool detector=false,identity=false,speech=false;
    auto report=[&] {
        if(detector!=vision_.detecting()) {
            detector=vision_.detecting(); store_.log(detector?"yunet.load":"yunet.unload");
        }
        if(identity!=vision_.identifying()) {
            identity=vision_.identifying(); store_.log(identity?"sface.load":"sface.unload");
        }
        if(speech!=asr_.loaded()) {
            speech=asr_.loaded(); store_.log(speech?"zipformer.load":"zipformer.unload");
        }
    };
    for(;;) {
        std::optional<Job> job;
        uint64_t epoch;
        bool purge;
        {
            std::unique_lock lock(mutex_);
            auto ready=[&]{return stopping_ || reset_ || image_ || !audio_.empty();};
            // Sleep to the earliest unload deadline, or until there is real work.
            // A live streaming recognizer cannot expire between microphone blocks.
            auto due=vision_.expires_at(),other=asr_.expires_at();
            if(other && (!due || other<due)) due=other;
            const auto now=now_ms();
            if(!due) wake_.wait(lock,ready);
            else if(due>now) wake_.wait_for(lock,std::chrono::milliseconds(due-now),ready);
            if(stopping_) break;
            epoch=epoch_;
            purge=std::exchange(reset_,false);
            if(!audio_.empty()) {
                auto& front=audio_.front();
                job=Job{front.kind,front.at,std::move(front.bytes)};
                audio_.pop_front();
                if(audio_.size()<100 && job->kind==K::Samples)starting_=false;
            }
            else job=std::exchange(image_,{});
        }
        eco(false);
        if(purge) {vision_.unload();asr_.unload();}
        vision_.expire(now_ms()); asr_.expire(now_ms()); report();
        if(!job) {eco(true);continue;}
        auto& j=*job;
        try {
            if(j.kind==K::Image) {
                if(!asr_.streaming() && now_ms()-j.at<=wire::lease_ms) {
                    auto result=vision_.run(j.bytes,j.at,j.identify,j.owner,j.enroll);
                    if(result.enrolled || result.similarity) vision_.identity_finished(now_ms());
                    publish(epoch,{R::Image,j.at,std::move(result),{},j.pose});
                }
            } else if(j.kind==K::Begin) {
                // Speech owns the single inference worker until end of utterance.
                vision_.unload();
                asr_.begin(j.at);
            } else if(asr_.streaming() && (j.kind==K::Finish || asr_.feed(j.bytes,j.at))) {
                auto text=asr_.finish(now_ms());
                asr_.transcription_finished(now_ms());
                store_.log(text.empty()?"asr.empty":"asr.nonempty");
                publish(epoch,{R::Transcript,j.at,{},std::move(text)});
            }
        } catch(...) {
            if(j.kind==K::Image) {
                vision_.unload(); store_.log("vision.error");
                publish(epoch,{R::ImageFailure,j.at});
            } else {
                asr_.unload(); store_.log("asr.error");
                publish(epoch,{R::AudioFailure,j.at});
            }
        }
        report(); eco(true);
    }
    vision_.unload(); asr_.unload(); report();
}
}
