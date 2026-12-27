#include "core/wire.hpp"
namespace device {
bool make_header(Header& h, Type type, uint32_t gen, uint32_t seq, Ms now, size_t n) {
    if (!gen || !seq) return false;
    switch (type) {
    case Type::State: case Type::Caps: if (n!=4 && n!=8) return false; break;
    case Type::Update: if(n!=5)return false;break;
    case Type::Service: if(n!=8)return false;break;
    case Type::Playback: case Type::Ack: if (n!=4) return false; break;
    case Type::Ping: if (n) return false; break;
    case Type::Event: if (n!=1) return false; break;
    case Type::Error: if (!n || n>512) return false; break;
    case Type::Jpeg: if (!n || n>jpeg_max) return false; break;
    case Type::Pcm: if (n!=pcm_length) return false; break;
    default: return false;
    }
    put16(&h[0],0x4252);
    h[2]=1;
    h[3]=uint8_t(type);
    put16(&h[4],0);
    put16(&h[6],24);
    put32(&h[8],gen);
    put32(&h[12],seq);
    put32(&h[16],uint32_t(now));
    put32(&h[20],uint32_t(n));
    return true;
}

bool Parser::header() {
    const auto* p=bytes_.data();
    if (u16(p)!=0x4252 || p[2]!=1 || u16(p+4) || u16(p+6)!=24 ||
        !u32(p+8) || !u32(p+12)) return false;
    const uint32_t len=u32(p+20);
    switch (Type(p[3])) {
    case Type::Hello: case Type::Ping: if (len) return false; break;
    case Type::Update: if(len<5 || len>517)return false;break;
    case Type::Service: if(len!=1)return false;break;
    case Type::Wifi: if(len<provisioning::min_size || len>provisioning::max_size) return false; break;
    case Type::Time: if (len!=8) return false; break;
    case Type::Set: case Type::Error: if (!len || len>512) return false; break;
    case Type::Play: if (len!=4 && len!=4+pcm_length) return false; break;
    case Type::Event: if (len!=1) return false; break;
    case Type::Ack: if (len!=4) return false; break;
    default: return false;
    }
    want_=24+len;
    return true;
}

bool valid_command(View b) {
    if (b.empty() || b.size()>512) return false;
    const auto* p=b.data()+1;
    switch (Op(b[0])) {
    case Op::Stop: return b.size()==1;
    case Op::Policy: return b.size()==4 && b[1]<=2 && b[2]<=5 && b[3]<=15;
    case Op::Track:
        return b.size()==5 && int16_t(u16(p))>=-6000 && int16_t(u16(p))<=6000 &&
               int16_t(u16(p+2))>=-2000 && int16_t(u16(p+2))<=3000;
    case Op::Status: return b.size()==3 && b[1]<=100 && b[2]<=100;
    case Op::Timer: return b.size()==5 && u32(p)>0 && u32(p)<=86400;
    case Op::Alarm: return b.size()==5 && u32(p)<1440;
    case Op::Emotion: return b.size()==2 && b[1]<=4;
    case Op::Identity: return b.size()==2 && b[1]<=1;
    case Op::Text: case Op::Schedule: return b.size()>1;
    }
    return false;
}

bool Parser::valid() const {
    if (Type(bytes_[3])==Type::Service) return bytes_[24]<=7;
    if (Type(bytes_[3])==Type::Wifi) return provisioning::valid(View(bytes_).subspan(24,want_-24));
    if (Type(bytes_[3])==Type::Play) {
        const uint16_t tag=u16(bytes_.data()+26);
        return u16(bytes_.data()+24) && (want_==28 ? tag==play_cancel :
                (tag&0x7fff)<play_limit && tag!=play_limit-1);
    }
    if (Type(bytes_[3])==Type::Set) return valid_command(View(bytes_).subspan(24,want_-24));
    return Type(bytes_[3])!=Type::Event || bytes_[24]==uint8_t(Event::Confirm);
}
}
