#include "protocol/frame.hpp"
#include <algorithm>
#include <cstring>
#include <utility>

namespace robot::wire {
namespace {
void bounds(size_t n, size_t at, size_t width) {
    if (at>n || n-at<width) throw Error("field outside frame");
}
void check_length(Type type, size_t n) {
    bool ok=false;
    switch (type) {
    case Type::Hello: case Type::Ping: ok=n==0; break;
    case Type::State: case Type::Caps: ok=n==4 || n==8; break;
    case Type::Ack: ok=n==4; break;
    case Type::Update: ok=n>=5&&n<=517;break;
    case Type::Service: ok=n==1 || n==8; break;
    case Type::Wifi: ok=n>=provisioning::min_size && n<=provisioning::max_size; break;
    case Type::Time: ok=n==8; break;
    case Type::Event: ok=n==1; break;
    case Type::Set: case Type::Error: ok=n>0 && n<=512; break;
    case Type::Play: ok=n==4 || n==4+pcm_size; break;
    case Type::Playback: ok=n==4; break;
    case Type::Pcm: ok=n==pcm_size; break;
    case Type::Jpeg: ok=n>0 && n<=jpeg_max; break;
    }
    if (!ok) throw Error("invalid type or payload length");
}
void validate(const Frame& f) {
    if(!f.generation || !f.seq || f.flags) throw Error("invalid session fields");
    const auto& b=f.data;
    if(f.type==Type::Event && (b[0]<uint8_t(Event::Talk) || b[0]>uint8_t(Event::Ask)))
        throw Error("unknown event");
    if(f.type==Type::Play || f.type==Type::Playback) {
        const auto tag=le16(b,2);
        if(!le16(b,0)) throw Error("invalid speech stream");
        if(f.type==Type::Play) {
            if(b.size()==4 ? tag!=play_cancel :
               (tag&0x7fff)>=play_limit || tag==play_limit-1) throw Error("invalid speech block");
        } else if(tag>play_limit && tag!=play_done && tag!=play_failed) throw Error("invalid speech progress");
    }
    if(f.type==Type::Service && b.size()==1 && b[0]>7)throw Error("invalid display pattern");
    if(f.type==Type::Wifi && !provisioning::valid(b)) throw Error("invalid Wi-Fi profile");
    if(f.type!=Type::Set) return;
    bool ok=false;
    switch (Op(b[0])) {
    case Op::Stop: ok=b.size()==1; break;
    case Op::Policy: ok=b.size()==4 && b[1]<=2 && b[2]<=5 && b[3]<=15; break;
    case Op::Status: ok=b.size()==3 && b[1]<=100 && b[2]<=100; break;
    case Op::Track:
        if (b.size()==5) {
            int pan=int16_t(le16(b,1)), tilt=int16_t(le16(b,3));
            ok=pan>=-6000 && pan<=6000 && tilt>=-2000 && tilt<=3000;
        }
        break;
    case Op::Timer: ok=b.size()==5 && le32(b,1)>0 && le32(b,1)<=86400; break;
    case Op::Alarm: ok=b.size()==5 && le32(b,1)<1440; break; // minutes since local midnight
    case Op::Text: case Op::Schedule: ok=b.size()>1; break;
    case Op::Identity: ok=b.size()==2 && b[1]<=1; break;
    case Op::Emotion: ok=b.size()==2 && b[1]<=4; break;
    }
    if (!ok) throw Error("invalid SET");
}
}
uint16_t le16(View b, size_t at) {
    bounds(b.size(),at,2);
    return uint16_t(b[at] | (uint16_t(b[at+1])<<8));
}
uint32_t le32(View b, size_t at) {
    bounds(b.size(),at,4);
    return uint32_t(le16(b,at)) | (uint32_t(le16(b,at+2))<<16);
}
void put16(Bytes& b, size_t at, uint16_t x) {
    bounds(b.size(),at,2);
    b[at]=uint8_t(x); b[at+1]=uint8_t(x>>8);
}
void put32(Bytes& b, size_t at, uint32_t x) {
    bounds(b.size(),at,4);
    put16(b,at,uint16_t(x)); put16(b,at+2,uint16_t(x>>16));
}
Bytes encode(const Frame& frame) {
    check_length(frame.type,frame.data.size());
    validate(frame);
    Bytes out(header_size+frame.data.size());
    put16(out,0,magic); out[2]=version; out[3]=uint8_t(frame.type);
    put16(out,4,frame.flags); put16(out,6,header_size);
    put32(out,8,frame.generation); put32(out,12,frame.seq);
    put32(out,16,frame.mono_ms); put32(out,20,uint32_t(frame.data.size()));
    std::copy(frame.data.begin(),frame.data.end(),out.begin()+header_size);
    return out;
}
void Decoder::feed(View input, const Receiver& accept) {
    while (!input.empty()) {
        if (used_<header_size) {
            size_t count=std::min(input.size(),header_size-used_);
            std::memcpy(header_.data()+used_,input.data(),count);
            input=input.subspan(count); used_+=count;
            if(used_!=header_size) continue;
            const View h=header_;
            if(le16(h,0)!=magic || h[2]!=version || le16(h,6)!=header_size || le16(h,4))
                throw Error("bad frame header");
            const auto type=Type(h[3]);
            uint32_t n=le32(h,20);
            check_length(type,n);
            if(!le32(h,8) || !le32(h,12)) throw Error("empty generation or sequence");
            frame_=Frame{type,le32(h,8),le32(h,12),le32(h,16),Bytes(n)};
        }
        size_t offset=used_-header_size;
        size_t count=std::min(input.size(),frame_.data.size()-offset);
        if(count) std::memcpy(frame_.data.data()+offset,input.data(),count);
        input=input.subspan(count); used_+=count;
        if(used_==header_size+frame_.data.size()) {
            validate(frame_);
            used_=0;
            accept(std::move(frame_));
        }
    }
}
Session::Session(uint32_t generation) : generation_(generation) {
    if(!generation_) throw Error("zero generation");
}
bool Session::accept(const Frame& frame) {
    if(frame.generation!=generation_ || frame.seq<=received_) return false;
    received_=frame.seq; return true;
}
Frame Session::make(Type type, Ms now, Bytes data) {
    if(sent_==UINT32_MAX) throw Error("renew session");
    return {type,generation_,++sent_,uint32_t(now),std::move(data)};
}
Bytes number(Op op,uint32_t n) { Bytes b(5); b[0]=uint8_t(op); put32(b,1,n); return b; }
Bytes ack(uint32_t n) { Bytes b(4); put32(b,0,n); return b; }
Bytes time_sync(int64_t utc) {
    Bytes b(8); put32(b,0,uint32_t(utc)); put32(b,4,uint32_t(uint64_t(utc)>>32)); return b;
}
Bytes track(int pan,int tilt) {
    Bytes b(5); b[0]=uint8_t(Op::Track);
    put16(b,1,uint16_t(std::clamp(pan,-6000,6000)));
    put16(b,3,uint16_t(std::clamp(tilt,-2000,3000)));
    return b;
}
Bytes text(Op op,std::string_view utf8) {
    size_t n=std::min<size_t>(511,utf8.size());
    while(n && n<utf8.size() && (uint8_t(utf8[n])&0xc0)==0x80) --n;
    if(!n) throw Error("empty text");
    Bytes b{uint8_t(op)}; b.insert(b.end(),utf8.begin(),utf8.begin()+n);
    return b;
}
}
