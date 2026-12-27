#pragma once
#include "core/control.hpp"
#include "../../../shared/update.hpp"

namespace device {
struct Reply {
    Type type{};
    uint8_t size{};
    std::array<uint8_t,8> data{};
    View view() const { return View(data).first(size); }
};

// One object per authenticated byte stream. A probing CDC peer can exchange
// heartbeats, but has no access to TCP's controls, audio, image or event queue.
class Session {
    Parser parser_;
    provisioning::Profile pending_wifi_;
    uint32_t wifi_seq_{};
    upgrade::Receiver update_{};
    std::array<uint8_t,517> block_{};
    size_t block_size_{};
    Link link_;
    bool pair_, active_{}, sent_confirm_{}, commit_{};
    uint32_t gen_{}, rx_{}, tx_{};
    Ms last_{}, started_{}, state_at_{};
    unsigned code_{};
    Snapshot prior_{};
    std::array<Reply,16> queue_{};
    size_t head_{}, count_{};
    bool enqueue(Reply r);
    bool accept(Control& target, const Frame& frame, Ms now);
public:
    Session(Link link, Ms now, bool provisional=false, unsigned code=0)
        : link_(link), pair_(provisional), last_(now), code_(code) {}
    bool valid(const Control& target, Ms now) const;
    bool feed(Control& target, View data, Ms now);
    bool next(Control& target, Reply& out, Ms now);
    bool header(Header& h, Type t, Ms now, size_t n);
    bool owns(const Control& t) const { return active_ && t.current(link_,gen_); }
    void drop(Control& target);
    bool update_pending() const {return block_size_!=0;}
    bool persist_update(bool (*write)(View));
    bool wifi_pending() const {return wifi_seq_!=0;}
    bool persist_wifi(bool (*save)(View));
    bool commit_pair() const { return commit_; }
    uint32_t generation() const { return gen_; }
};
}
