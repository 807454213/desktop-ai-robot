#include "core/session.hpp"
namespace device {
bool Session::enqueue(Reply r) {
    if (count_==queue_.size()) return false;
    queue_[(head_+count_++)%queue_.size()]=r;
    return true;
}
bool Session::valid(const Control& t, Ms now) const {
    if (commit_ || now<last_ || now-last_>=heartbeat_ms) return false;
    if (link_==Link::Cdc && !t.usb()) return false;
    if (active_) return owns(t);
    if (!gen_) return true;
    return pair_?t.pairing():!t.pairing() && t.reusable(gen_);
}
bool Session::accept(Control& t, const Frame& f, Ms now) {
    if (commit_) return false;
    if (!gen_) {
        if (f.type!=Type::Hello || !t.reusable(f.gen)) return false;
        if (pair_) {
            if (link_!=Link::Cdc || !t.begin_pair(code_,now)) return false;
        } else if (t.pairing()) return false;
        else if (link_==Link::Tcp) {
            if (!t.bind(link_,f.gen,now)) return false;
            active_=true;
        }
        gen_=f.gen;
        rx_=f.seq;
        started_=last_=state_at_=now;
        prior_=t.snapshot();
        if(link_==Link::Cdc && !pair_) {prior_.bytes[0]|=WifiSetup;prior_.bytes[1]=0xfe;}
        return enqueue({Type::Caps,8,prior_.bytes});
    }
    if (gen_!=f.gen || f.seq<=rx_) return true; // no liveness credit on replay
    if (f.type==Type::Hello || f.type==Type::Error) return false;
    rx_=f.seq;
    last_=now;
    if (active_) t.touch(now);
    if (f.type==Type::Ack) return true;
    if (f.type==Type::Ping) {
        Reply a{Type::Ack,4};
        put32(a.data.data(),f.seq);
        return enqueue(a);
    }
    if (pair_) {
        commit_=f.type==Type::Event && sent_confirm_ && t.confirming();
        return commit_; // only a two-sided physical confirmation can persist a key
    }
    if(f.type==Type::Update){
        if(link_!=Link::Cdc || !owns(t) || !t.usb() || t.low() || t.privacy() ||
           t.preferences().mode==Mode::Meeting || wifi_pending() || block_size_ || !update_.accept(f.data))return false;
        if(f.data[0]==upgrade::start)t.quiet_update();
        std::copy(f.data.begin(),f.data.end(),block_.begin());block_size_=f.data.size();
        return true;
    }
    if(update_.total)return false;
    // Reserved unknown charge code 0xfe advertises USB diagnostics. Old hosts
    // ignore byte 1 and never receive the new response without a request.
    if (f.type==Type::Service) {
        if(link_!=Link::Cdc || !owns(t) || !t.usb())return false;
        Reply info{Type::Service,8,{0,2,3,t.panel_test(f.data[0],now)}};
        put32(info.data.data()+4,t.address());
        return enqueue(info);
    }
    if (f.type==Type::Wifi) {
        // Never provision over TCP, a pairing handshake or a probing USB connection.
        if(link_!=Link::Cdc || !owns(t) || !t.usb() || wifi_pending()) return false;
        std::copy(f.data.begin(),f.data.end(),pending_wifi_.raw.begin());
        pending_wifi_.size=f.data.size();
        wifi_seq_=f.seq;
        return true;
    }
    if (f.type==Type::Play) {
        // No provisional audio, no claim of ownership through a media packet.
        return owns(t) && t.handle(f,now);
    }
    if (f.type!=Type::Time && f.type!=Type::Set) return false;
    if (!active_) {
        if (link_!=Link::Cdc || now-started_<2000 || !t.bind(link_,gen_,now)) return false;
        active_=true;
    }
    if (!t.handle(f,now)) return false;
    Reply ack{Type::Ack,4};
    put32(ack.data.data(),f.seq);
    return enqueue(ack);
}
bool Session::persist_update(bool (*write)(View)) {
    if(!block_size_ || !write || !write(View(block_).first(block_size_)))return false;
    Reply r{Type::Update,5};
    upgrade::tag(r.data.data(),block_[0],update_.offset);
    block_size_=0;
    return enqueue(r);
}
bool Session::persist_wifi(bool (*save)(View)) {
    if(!wifi_pending()) return false;
    const bool ok=save && save(pending_wifi_.bytes());
    pending_wifi_.clear();
    Reply ack{Type::Ack,4};
    put32(ack.data.data(),wifi_seq_);
    wifi_seq_=0;
    return ok && enqueue(ack);
}
bool Session::feed(Control& t, View in, Ms now) {
    if (!valid(t,now) ||
        !parser_.feed(in,[&](const Frame& f){ return accept(t,f,now); })) {
        drop(t);
        return false;
    }
    return true;
}
bool Session::next(Control& t, Reply& out, Ms now) {
    if (!gen_ || !valid(t,now)) return false;
    if (count_) {
        out=queue_[head_];
        head_=(head_+1)%queue_.size();
        --count_;
        return true;
    }
    if (pair_ && !sent_confirm_ && t.confirming()) {
        out={Type::Event,1,{uint8_t(Event::Confirm)}};
        sent_confirm_=true;
        return true;
    }
    Event e{};
    if (owns(t) && t.pop(e)) {
        out={Type::Event,1,{uint8_t(e)}};
        return true;
    }
    std::array<uint8_t,4> playback{};
    if (owns(t) && t.sound().report(playback)) {
        out={Type::Playback,4};
        std::copy(playback.begin(),playback.end(),out.data.begin());
        return true;
    }
    auto state=t.snapshot();
    if(link_==Link::Cdc && !pair_) {state.bytes[0]|=WifiSetup;state.bytes[1]=0xfe;}
    if (state.bytes[0]!=prior_.bytes[0] || now-state_at_>=1000 ||
        (now-state_at_>=100 && !std::equal(state.bytes.begin()+4,state.bytes.end(),prior_.bytes.begin()+4))) {
        state_at_=now;
        prior_=state;
        out={Type::State,8,state.bytes};
        return true;
    }
    return false;
}
bool Session::header(Header& h, Type t, Ms now, size_t len) {
    if (!gen_ || tx_==UINT32_MAX) return false;
    return make_header(h,t,gen_,++tx_,now,len);
}
void Session::drop(Control& target) {
    if (pair_ && gen_) target.cancel_pair();
    if (gen_) target.lost(link_,gen_);
    pending_wifi_.clear();wifi_seq_=0;
    active_=false;
    gen_=0;
    commit_=false;
}
}
