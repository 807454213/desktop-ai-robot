#include "vision/vision.hpp"
#include <onnxruntime_cxx_api.h>
#include <algorithm>
#include <cmath>

namespace robot::vision {
struct Runtime::Impl {
    Ort::Env env{nullptr};
    Impl() {
#ifdef ROBOT_SINGLE
        Ort::InitApi();
#endif
        const auto& api=Ort::GetApi();
        Ort::ThreadingOptions threads;
        threads.SetGlobalIntraOpNumThreads(1).SetGlobalInterOpNumThreads(1).SetGlobalSpinControl(0);
        OrtEnv* global=nullptr;
        Ort::ThrowOnError(api.CreateEnvWithGlobalThreadPools(
            ORT_LOGGING_LEVEL_ERROR,"RobotHost",threads,&global));
        env=Ort::Env(global);
        env.DisableTelemetryEvents();
    }
};
Runtime::Runtime() : impl_(std::make_unique<Impl>()) {}
Runtime::~Runtime()=default;
namespace {
class Graph {
    Ort::Session model_{nullptr};
    std::string input_;
    std::vector<std::string> names_;
    std::array<int64_t,4> shape_;
public:
    Graph(Ort::Env& env,const fs::path& path,int side) : shape_{1,3,side,side} {
        Ort::SessionOptions opt;
        opt.DisablePerSessionThreads().SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL)
            .SetGraphOptimizationLevel(ORT_ENABLE_EXTENDED).DisableCpuMemArena();
        model_=Ort::Session(env,path.c_str(),opt);
        Ort::AllocatorWithDefaultOptions alloc;
        if(model_.GetInputCount()!=1 || model_.GetOutputCount()!=(side==640?12:1))
            throw std::runtime_error("unexpected model I/O");
        input_=model_.GetInputNameAllocated(0,alloc).get();
        if(side==640) {
            for(auto head:{"cls_","obj_","bbox_","kps_"})
                for(auto step:{8,16,32}) names_.push_back(head+std::to_string(step));
        } else names_.emplace_back(model_.GetOutputNameAllocated(0,alloc).get());
    }
    std::vector<Ort::Value> run(std::vector<float>& pixels) {
        const char* in=input_.c_str();
        std::array<const char*,12> out{};
        for(size_t i=0;i<names_.size();++i) out[i]=names_[i].c_str();
        auto mem=Ort::MemoryInfo::CreateCpu(OrtDeviceAllocator,OrtMemTypeDefault);
        auto tensor=Ort::Value::CreateTensor<float>(mem,pixels.data(),pixels.size(),shape_.data(),shape_.size());
        return model_.Run(Ort::RunOptions{nullptr},&in,&tensor,1,out.data(),names_.size());
    }
};
const float* tensor(const Ort::Value& value, size_t n) {
    auto info=value.GetTensorTypeAndShapeInfo();
    if(info.GetElementType()!=ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || info.GetElementCount()!=n)
        throw std::runtime_error("wrong model output");
    return value.GetTensorData<float>();
}
std::vector<Face> detect(Graph& model,const Image& img) {
    auto in=letterbox(img);
    auto results=model.run(in.nchw);
    std::vector<Face> proposals;
    for(int level=0;level<3;++level) {
        const int stride=8<<level, columns=640/stride, n=columns*columns;
        const auto cls=tensor(results[level],n), obj=tensor(results[level+3],n);
        const auto boxes=tensor(results[level+6],4*n), landmarks=tensor(results[level+9],10*n);
        for(int i=0;i<n;++i) {
            float score=std::sqrt(std::clamp(cls[i],0.f,1.f)*std::clamp(obj[i],0.f,1.f));
            if(!(score>=.80f)) continue;
            auto box=boxes+4*i;
            auto x=[&](float d){return ((i%columns+d)*stride-in.left)/in.scale;};
            auto y=[&](float d){return ((i/columns+d)*stride-in.top)/in.scale;};
            float cx=x(box[0]),cy=y(box[1]);
            float w=std::exp(box[2])*stride/in.scale, h=std::exp(box[3])*stride/in.scale;
            if(!(cx>=0 && cy>=0 && cx<img.width && cy<img.height && w>=8 && h>=8 &&
                 w<2*img.width && h<2*img.height)) continue;
            Face f{cx-w/2,cy-h/2,w,h,score,{}};
            for(int j=0;j<5;++j) f.points[j]={x(landmarks[10*i+2*j]),y(landmarks[10*i+2*j+1])};
            proposals.push_back(f);
        }
    }
    return nms(std::move(proposals),.3f);
}
}
struct Engine::Impl {
    Ort::Env& env;
    fs::path root;
    std::unique_ptr<Graph> detector,identifier;
    unsigned consecutive{};
    Millis last_id{},last_seen{};
    Point previous{},smooth{};
    std::optional<Point> owner_center;
    float owner_size{};
    Millis owner_seen{};
    Impl(Ort::Env& e,fs::path dir):env(e),root(std::move(dir)){}
};
Engine::Engine(Runtime& r,const fs::path& models):impl_(std::make_unique<Impl>(r.impl_->env,models)){}
Engine::~Engine()=default;
bool Engine::identifying() const { return bool(impl_->identifier); }
bool Engine::detecting() const { return bool(impl_->detector); }
void Engine::identity_finished(Millis now) { if(identifying()) impl_->last_id=now; }
Millis Engine::expires_at() const { return identifying()?impl_->last_id+10000:0; }
void Engine::expire(Millis now) {
    if(identifying() && now>=expires_at()) impl_->identifier.reset();
}
void Engine::unload() {
    impl_->consecutive=0;
    impl_->owner_center.reset();
    impl_->detector.reset(); impl_->identifier.reset();
}
Result Engine::run(wire::View jpeg,Millis now,bool allow_identity,
                   const std::optional<Embedding>& owner,bool enroll) {
    auto& s=*impl_;
    expire(now);
    auto img=decode_jpeg(jpeg);
    if(!s.detector) s.detector=std::make_unique<Graph>(s.env,s.root/L"face_detection_yunet_2023mar.onnx",640);
    auto faces=detect(*s.detector,img);
    if(faces.empty()) { s.consecutive=0; s.owner_center.reset(); return {}; }
    auto center=[&](const Face& f) {
        return Point{(f.x+f.w/2)/img.width,(f.y+f.h/2)/img.height};
    };
    auto distance=[](Point a,Point b) { return std::hypot(a.x-b.x,a.y-b.y); };
    const Face* selected=&faces.front();
    if(!owner || enroll || now-s.owner_seen>1600) s.owner_center.reset();
    if(s.owner_center) {
        auto nearest=std::min_element(faces.begin(),faces.end(),[&](const Face& a,const Face& b){
            return distance(center(a),*s.owner_center)<distance(center(b),*s.owner_center);
        });
        // A large position/size jump loses identity continuity. Recheck instead of
        // transferring the owner label to a different person.
        if(distance(center(*nearest),*s.owner_center)<.15f &&
           std::abs(nearest->w/img.width-s.owner_size)<.10f) selected=&*nearest;
        else s.owner_center.reset();
    }
    const auto chosen=center(*selected);
    Result r; r.found=true; r.score=selected->score; r.cx=chosen.x; r.cy=chosen.y;
    if(now-s.last_seen>1600 || distance(chosen,s.previous)>.22f) s.consecutive=0;
    // Keep detection, embeddings and ownership comparisons on the raw coordinates.
    // Smooth only contiguous motion targets. Never blend a new face with the old one.
    if(s.consecutive && now>=s.last_seen && now-s.last_seen<=450 &&
       distance(chosen,s.previous)<.12f){
        r.cx=.65f*chosen.x+.35f*s.smooth.x;
        r.cy=.65f*chosen.y+.35f*s.smooth.y;
    }
    s.smooth={r.cx,r.cy};
    s.previous=chosen; s.last_seen=now;
    if(s.owner_center) { s.owner_center=chosen; s.owner_seen=now; s.owner_size=selected->w/img.width; }
    if(enroll && faces.size()!=1) s.consecutive=0;
    else s.consecutive=std::min(s.consecutive+1,3u);
    const Millis cooldown=faces.size()>1 && !s.owner_center?2000:30000;
    if(!allow_identity || (!owner && !enroll) || s.consecutive<3 ||
       (s.last_id && now<s.last_id+cooldown)) return r;
    // Identity remains an optional convenience match, bounded per recognition cycle.
    struct Activity {
        std::atomic<bool>& flag;
        explicit Activity(std::atomic<bool>& x):flag(x){flag=true;}
        ~Activity(){flag=false;}
    } activity(comparing_);
    if(!s.identifier) s.identifier=std::make_unique<Graph>(s.env,s.root/L"face_recognition_sface_2021dec.onnx",112);
    auto embed=[&](const Face& f) {
        auto crop=aligned_rgb(img,f);
        auto out=s.identifier->run(crop);
        Embedding embedding{};
        std::copy_n(tensor(out.front(),embedding.size()),embedding.size(),embedding.begin());
        return embedding;
    };
    if(enroll) {
        auto embedding=embed(*selected);
        (void)cosine(embedding,embedding);
        r.enrolled=embedding;
    } else {
        float best=-2.f;
        const Face* match=nullptr;
        // Prefer the currently tracked candidate, then up to three other faces.
        best=cosine(embed(*selected),*owner);
        match=selected;
        unsigned checked=1;
        for(const auto& face:faces) {
            if(&face==selected) continue;
            if(checked++>=4) break;
            float score=cosine(embed(face),*owner);
            if(score>best) {best=score; match=&face;}
        }
        r.similarity=best;
        if(best>=.5f) {
            const Point p=center(*match);
            r.cx=p.x; r.cy=p.y; r.score=match->score;
            s.smooth=p; s.owner_center=p; s.owner_size=match->w/img.width; s.owner_seen=now;
            s.previous=p;
        } else s.owner_center.reset();
    }
    s.last_id=now; s.consecutive=0;
    return r;
}
}
