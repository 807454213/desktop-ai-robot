#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>

namespace upgrade {
using Block=std::span<const uint8_t>;
constexpr size_t maximum=0x300000, chunk=512, header_bytes=288;
constexpr uint8_t start=1, data=2, commit=3;
inline uint32_t get(Block p){return uint32_t(p[1])|uint32_t(p[2])<<8|uint32_t(p[3])<<16|uint32_t(p[4])<<24;}
inline void tag(uint8_t* p,uint8_t code,uint32_t value){
    p[0]=code;for(int k=0;k<4;k++)p[k+1]=uint8_t(value>>(8*k));
}
inline bool image(Block b){
    if(b.size()<header_bytes || b[0]!=0xe9 || b[12]!=9 || b[13] || b[23]!=1 ||
       std::memcmp(b.data()+32,"\x32\x54\xcd\xab",4) || std::memcmp(b.data()+80,"RobotDevice",12))return false;
    // ESP-IDF application descriptor. Keep the displayed version printable.
    for(unsigned i=48;i<80;i++){
        if(!b[i])return i>48;
        if(b[i]<33 || b[i]>126)return false;
    }
    return false;
}
struct Receiver {
    uint32_t total{},offset{};
    bool done{};
    bool accept(Block b){
        if(b.size()<5||done)return false;
        auto value=get(b);auto body=b.subspan(5);
        if(b[0]==start){
            if(total||value<4096||value>maximum||body.size()!=chunk||!image(body))return false;
            total=value;offset=chunk;return true;
        }
        if(!total||value!=offset)return false;
        if(b[0]==commit)return done=body.empty()&&offset==total;
        if(b[0]!=data||body.empty()||body.size()!=std::min<size_t>(chunk,total-offset))return false;
        offset+=uint32_t(body.size());return true;
    }
};
}
