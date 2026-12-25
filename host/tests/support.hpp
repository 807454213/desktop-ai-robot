#pragma once
#include "app/platform.hpp"
#include "protocol/frame.hpp"
#include <stdexcept>
#include <iostream>
#define CHECK(...) do { if(!(__VA_ARGS__)) throw std::runtime_error(std::string(__FILE__)+":"+std::to_string(__LINE__)+" failed: "+ #__VA_ARGS__); } while(0)
namespace robot::test {
wire::Bytes sample_jpeg(const fs::path& root,int w,int h,bool two_faces=false);
wire::Bytes sample_pcm(const fs::path& root);
template<class F> void rejects(F f) {
    bool caught=false;
    try { f(); } catch(const std::exception&) { caught=true; }
    CHECK(caught);
}
}
