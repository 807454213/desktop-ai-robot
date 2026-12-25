#include "core/playback.hpp"

namespace device {
void Playback::enter() {
#ifdef ESP_PLATFORM
    portENTER_CRITICAL(&mux_);
#endif
}
void Playback::leave() {
#ifdef ESP_PLATFORM
    portEXIT_CRITICAL(&mux_);
#endif
}
uint8_t Playback::sample() {
    uint8_t out=silence;
#ifdef ESP_PLATFORM
    portENTER_CRITICAL_ISR(&mux_);
#endif
    if (play_) {
        if (read_<ready_) {
            out=blocks_[read_%capacity][at_++];
            if (at_==samples) { at_=0; ++read_; }
        } else {
            // A missed deadline is terminal. Late data must not restart the phrase.
            underrun_=true;
            play_=false;
        }
    }
#ifdef ESP_PLATFORM
    portEXIT_CRITICAL_ISR(&mux_);
#endif
    return out;
}
void Playback::outputs_applied(bool carrier, bool enabled, Ms at) {
    attached_=true;
    // A disconnect erases the phrase immediately. Keep the physical shutdown
    // delay across a session reset, even if another transport takes over.
    if (driven_ && !enabled) quiet_until_=at+150;
    driven_=enabled;
    if (!waiting_) return;
    if ((phase_==Phase::Bias && carrier && !enabled) ||
        (phase_==Phase::Warm && carrier && enabled) ||
        (phase_==Phase::Tail && !enabled)) {
        phase_at_=at;
        waiting_=false;
    }
}
void Playback::reset() {
    enter();
    play_=underrun_=false; ready_=read_=at_=0;
    leave();
    if (total_) for (auto& b:blocks_) b.fill(silence);
    phase_=Phase::Idle;
    id_=highest_=total_=consumed_=notice_id_=notice_=0;
    waiting_=last_=success_=false;
}
void Playback::begin(uint16_t id, Ms now) {
    id_=id; total_=consumed_=0; last_=success_=false;
    phase_=Phase::Bias; waiting_=attached_; phase_at_=last_receive_=now;
    enter();
    read_=at_=ready_=0; play_=underrun_=false;
    leave();
}
void Playback::finish(bool success, Ms now) {
    enter();
    play_=false; ready_=at_=read_=0;
    leave();
    for (auto& b:blocks_) b.fill(silence);
    success_=success;
    phase_=Phase::Tail; waiting_=attached_; phase_at_=now;
}
void Playback::abort(Ms now) {
    if (phase_==Phase::Tail) success_=false;
    else if (active()) finish(false,now);
}
bool Playback::append(const Block& b) {
    enter();
    const bool room=!underrun_ && total_-read_<int(capacity);
    leave();
    if (!room) return false;
    blocks_[total_%capacity]=b;
    ++total_;
    enter();
    ready_=total_;
    leave();
    return true;
}

bool Playback::receive(View b, Ms now, bool allowed) {
    if (b.size()!=pcm_length+4 && b.size()!=4) return false;
    const auto id=u16(b.data()), tag=u16(b.data()+2);
    const uint16_t index=tag & 0x7fff;
    if (!id) return false;
    if (b.size()==4) {
        if (tag!=play_cancel) return false;
        if (id==id_) abort(now);
        highest_=std::max(highest_,id);
        return true;
    }
    if (index>=play_limit || tag==play_limit-1) return false;
    if (id>highest_) {
        highest_=id;
        if (!allowed || index || active()) {
            notice_id_=id; notice_=play_failed;
            return true;
        }
        begin(id,now);
    } else if (id!=id_ || phase_==Phase::Tail) {
        return true; // already consumed, cancelled or rejected, even with a fresh wire seq
    }
    if (!allowed || last_ || index!=total_ || now-last_receive_>400) {
        abort(now); return true;
    }
    Block block;
    for (unsigned i=0;i<samples;++i)
        block[i]=duty(int16_t(u16(b.data()+4+i*2)));
    if (!append(block)) { abort(now); return true; }
    last_=(tag&play_last)!=0;
    last_receive_=now;
    return true;
}
void Playback::cue(Ms now, bool alarm) {
    if (active()) return;
    // 1 kHz chime with a 5 ms fade at either edge. No audio files or clock dependency.
    static constexpr int sine[]={0,20,37,48,52,48,37,20,0,-20,-37,-48,-52,-48,-37,-20};
    begin(0,now);
    const unsigned count=alarm?9:4;
    Block b;
    for (unsigned k=0;k<count;++k) {
        for (unsigned i=0;i<samples;++i) {
            auto pos=k*samples+i;
            int fade=int(std::min({80u,pos,count*samples-pos-1}));
            b[i]=uint8_t(silence+sine[pos%16]*fade/80);
        }
        if (!append(b)) { abort(now);return; }
    }
    last_=true;
}
void Playback::tick(Ms now) {
    if (!active()) return;
    if (phase_==Phase::Tail) {
        // CTRL low, output already centred. Include the amplifier shutdown and echo tail.
        if (settled(now,150)) {
            if (id_) { notice_id_=id_; notice_=success_?play_done:play_failed; }
            phase_=Phase::Idle; id_=0; total_=0;
        }
        return;
    }
    if (!last_ && now-last_receive_>400) { abort(now); return; }
    if (phase_==Phase::Bias && !driven_ && now>=quiet_until_ && settled(now,25)) {
        phase_=Phase::Warm;
        waiting_=attached_;
        phase_at_=now;
    } else if (phase_==Phase::Warm && settled(now,155) && (last_ || total_>=4)) {
        phase_=Phase::Run;
        advanced_at_=now;
        enter(); play_=true; leave();
    } else if (phase_==Phase::Run) {
        enter();
        const uint16_t n=read_; const bool empty=underrun_;
        leave();
        if (n!=consumed_) {
            consumed_=n; advanced_at_=now;
            if (id_) { notice_id_=id_; notice_=n; }
        }
        if (last_ && n==total_) finish(true,now);
        else if (empty || now-advanced_at_>110) abort(now);
    }
}
bool Playback::report(std::array<uint8_t,4>& data) {
    if (!notice_id_) return false;
    put16(data.data(),notice_id_); put16(data.data()+2,notice_);
    notice_id_=0;
    return true;
}
}
