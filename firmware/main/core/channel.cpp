#include "core/channel.hpp"
namespace device {
Channel::Channel(Node& node, Mailbox& mail, Link link, Ms (*clock)())
    : node_(node), mail_(mail), link_(link), now_(clock), start_(clock()) {}
Channel::~Channel() {
    mail_.release(pending_);
    if (protocol_) {
        std::lock_guard guard(node_.lock);
        protocol_->drop(node_.state);
    }
}
bool Channel::active() const {
    std::lock_guard guard(node_.lock);
    return protocol_ && protocol_->owns(node_.state);
}
bool Channel::start(Identity& id, const Trust& trust, Stream stream) {
    bool synced;
    {
        std::lock_guard guard(node_.lock);
        synced=node_.state.utc(now_())!=0;
    }
    return tls_.init(id,trust,link_,synced,stream);
}
bool Channel::queue() {
    Reply r;
    Media m{};
    {
        std::lock_guard guard(node_.lock);
        const auto at=now_();
        if (!protocol_->valid(node_.state,at)) return false;
        if (protocol_->next(node_.state,r,at)) {
            std::copy_n(r.data.begin(),r.size,payload_.begin());
            pending_={View(payload_).first(r.size),r.type};
        } else if (protocol_->owns(node_.state) && !node_.cover_trip.load()) {
            m=node_.state.media();
        }
    }
    if (m.generation) pending_=mail_.take(m,payload_,now_());
    if (!pending()) return true;
    sent_=0;
    last_tx_=now_();
    return protocol_->header(header_,pending_.type,last_tx_,pending_.payload.size());
}
bool Channel::flush() {
    if (!pending()) return true;
    if (now_()-last_tx_>=600) return false;
    // At most one TLS record at a time. If permission changes in the middle of a frame,
    // discard the transport rather than append a header in the middle of ciphertext.
    if (pending_.type==Type::Pcm || pending_.type==Type::Jpeg) {
        std::lock_guard guard(node_.lock);
        if (node_.cover_trip.load() || !protocol_->owns(node_.state) ||
            node_.state.privacy() || node_.state.low() || !node_.state.media().generation) return false;
    }
    View data=sent_<header_.size()?View(header_).subspan(sent_):pending_.payload.subspan(sent_-header_.size());
    data=data.first(std::min<size_t>(3072,data.size()));
    const int n=tls_.write(data);
    if (n<0) return false;
    sent_+=size_t(n);
    if (sent_==header_.size()+pending_.payload.size()) mail_.release(pending_);
    return true;
}
Step Channel::service(bool (*save_wifi)(View),bool (*update)(View)) {
    if (node_.shutting_down || (link_==Link::Cdc && node_.usb_trip.load())) return Step::Close;
    if (!protocol_) {
        if (now_()-start_>=heartbeat_ms) return Step::Close;
        const int n=tls_.handshake();
        if (n<0) return Step::Close;
        if (!n) return Step::Continue;
        protocol_.emplace(link_,now_(),tls_.provisional(),tls_.code());
    }
    {
        std::lock_guard guard(node_.lock);
        if (!protocol_->valid(node_.state,now_())) return Step::Close;
    }
    // Nonblocking and bounded. Never hold the shared state mutex during crypto or I/O.
    std::array<uint8_t,536> buf;
    for (int i=0;i<6;++i) {
        const int n=tls_.read(buf);
        if (n<0) return Step::Close;
        if (!n) break;
        {
            std::lock_guard guard(node_.lock);
            const bool ok=protocol_->feed(node_.state,View(buf).first(n),now_());
            provisioning::wipe(std::span(buf).first(n));
            if (!ok) return Step::Close;
            if (protocol_->commit_pair()) return Step::SavePair;
        }
        // Flash writes may block. Keep them outside the actuator/state lock.
        if(protocol_->update_pending() && (node_.usb_trip.load() || node_.cover_trip.load() ||
            !active() || !protocol_->persist_update(update)))return Step::Close;
        if (protocol_->wifi_pending() && (node_.usb_trip.load() || !active() ||
            !protocol_->persist_wifi(save_wifi))) return Step::Close;
    }
    for (int i=0;i<4;++i) {
        if (!pending() && !queue()) return Step::Close;
        if (!pending()) break;
        size_t prior=sent_;
        if (!flush()) return Step::Close;
        if (pending() && prior==sent_) break;
    }
    return Step::Continue;
}
}
