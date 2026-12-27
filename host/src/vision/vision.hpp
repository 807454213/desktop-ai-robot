#pragma once
#include "app/platform.hpp"
#include "protocol/frame.hpp"
#include <array>
#include <atomic>
#include <memory>
#include <optional>

namespace robot::vision {
using Embedding=std::array<float,128>;
struct Point { float x,y; };
struct Face { float x,y,w,h,score; std::array<Point,5> points; };
struct Image { int width,height; wire::Bytes bgr; };
struct Input { float scale; int left,top; std::vector<float> nchw; };
Image decode_jpeg(wire::View bytes);
Input letterbox(const Image& src);
std::vector<Face> nms(std::vector<Face> faces,float threshold);
std::vector<float> aligned_rgb(const Image& img,const Face& f);
float cosine(const Embedding& a, const Embedding& b);
struct Result {
    bool found=false;
    float cx{},cy{},score{};
    std::optional<Embedding> enrolled;
    std::optional<float> similarity;
};

// Construct on the app thread before starting either model path. Destroy last.
class Runtime {
    struct Impl;
    std::unique_ptr<Impl> impl_;
    friend class Engine;
public:
    Runtime();
    ~Runtime();
    Runtime(const Runtime&)=delete;
};
class Engine {
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::atomic<bool> comparing_{};
public:
    Engine(Runtime&,const fs::path& models);
    ~Engine();
    Result run(wire::View jpeg, Millis now, bool allow_identity,
               const std::optional<Embedding>& owner, bool enroll);
    void identity_finished(Millis now);
    Millis expires_at() const;
    void expire(Millis now);
    void unload();
    bool detecting() const;
    bool identifying() const;
    bool comparing() const noexcept {return comparing_.load();}
};
}
