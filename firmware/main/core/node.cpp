#include "core/node.hpp"
namespace device {
void Mailbox::attach(std::span<uint8_t> buffers) {
    if (buffers.size()>=2*jpeg_max) {
        images_[0].ptr=buffers.data();
        images_[1].ptr=buffers.data()+jpeg_max;
    }
}
bool Mailbox::jpeg(Media tag, View frame, Ms now) {
    if (!tag.allows(Type::Jpeg) || frame.size()<4 || frame.size()>jpeg_max ||
        frame[0]!=0xff || frame[1]!=0xd8 || frame[frame.size()-2]!=0xff || frame.back()!=0xd9) return false;
    std::lock_guard guard(lock_);
    int i=images_[0].leased?1:0;
    auto& slot=images_[i];
    if (!slot.ptr || slot.leased) return false;
    if (slot.len>frame.size()) std::memset(slot.ptr+frame.size(),0,slot.len-frame.size());
    std::memcpy(slot.ptr,frame.data(),frame.size());
    slot.len=frame.size();
    slot.tag=tag;
    slot.at=now;
    pending_=i;
    return true;
}
bool Mailbox::pcm(Media tag, View samples, Ms now) {
    if (!tag.allows(Type::Pcm) || samples.size()!=pcm_length) return false;
    std::lock_guard guard(lock_);
    if (count_==audio_.size()) return false;
    auto& slot=audio_[(first_+count_++)%audio_.size()];
    std::memcpy(slot.data.data(),samples.data(),samples.size());
    slot.tag=tag;
    slot.at=now;
    return true;
}
Packet Mailbox::take(Media current, Pcm& copy, Ms now) {
    std::lock_guard guard(lock_);
    auto matches=[&](Media tag,Ms at,unsigned max_age) {
        return tag.generation==current.generation && tag.epoch==current.epoch &&
               now>=at && now-at<max_age;
    };
    while (count_) {
        auto& a=audio_[first_];
        first_=(first_+1)%audio_.size();
        --count_;
        if (current.recording && matches(a.tag,a.at,160)) {
            copy=a.data;
            return {copy,Type::Pcm};
        }
    }
    if (pending_>=0) {
        int index=pending_;
        pending_=-1;
        auto& slot=images_[index];
        if (current.fps && matches(slot.tag,slot.at,300)) {
            slot.leased=true;
            return {View(slot.ptr,slot.len),Type::Jpeg,index};
        }
        slot.clear();
    }
    return {};
}
void Mailbox::release(Packet& packet) {
    if (packet.slot>=0) {
        std::lock_guard guard(lock_);
        auto& slot=images_[packet.slot];
        slot.leased=false;
        if (slot.purge) slot.clear();
    }
    packet={};
}
void Mailbox::discard() {
    std::lock_guard guard(lock_);
    pending_=-1;
    count_=0;
    first_=0;
    for (auto& slot:images_) slot.clear();
    for (auto& a:audio_) a.data.fill(0);
}
void Vad::condition(Pcm& data) {
    // Level a voiced packet only. At most +6 dB, never amplify quiet tails.
    unsigned peak=0;
    for(unsigned i=0;i<data.size();i+=2)
        peak=std::max(peak,unsigned(std::abs(int(int16_t(u16(&data[i]))))));
    unsigned target=peak<600 ? 32768u : std::clamp(24000u*32768/peak,16384u,65536u);
    gain_=target<gain_?target:std::min(target,gain_+1024);
    for(unsigned i=0;i<data.size();i+=2){
        int sample=int16_t(u16(&data[i]));
        put16(&data[i],uint16_t(std::clamp(sample*int(gain_)/32768,-32768,32767)));
    }
}
bool Vad::accept(View b) {
    if (b.size()!=pcm_length) return false;
    int64_t sum=0, energy=0;
    for (unsigned i=0;i<pcm_length;i+=2) {
        int v=int16_t(u16(&b[i]));
        sum+=v;
        energy+=v*v;
    }
    constexpr int n=pcm_length/2;
    const auto power=unsigned((energy-sum*sum/n)/n);
    if(!hang_ && power<180*180)floor_=(floor_*7+power)/8;
    const unsigned threshold=std::max(180u*180u,floor_*2);
    if(power>=threshold)hang_=25; // RMS gate, 500 ms hangover
    if (!hang_) return false;
    --hang_;
    return true;
}
}
