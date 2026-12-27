#pragma once
#include "core/secure.hpp"
#include "core/node.hpp"
#include "core/session.hpp"
#include <optional>

namespace device {
enum class Step { Continue, Close, SavePair };
class Channel {
    Node& node_;
    Mailbox& mail_;
    Link link_;
    Ms (*now_)();
    Server tls_;
    Ms start_, last_tx_{};
    std::optional<Session> protocol_{};
    Header header_{};
    Pcm payload_{};
    Packet pending_{};
    size_t sent_{};
    bool queue();
    bool flush();
public:
    Channel(Node& node, Mailbox& mail, Link link, Ms (*clock)());
    ~Channel();
    bool start(Identity& identity, const Trust& trust, Stream stream);
    Step service(bool (*save_wifi)(View)=nullptr,bool (*update)(View)=nullptr);
    const Pin& peer() const { return tls_.peer(); }
    bool active() const;
    bool pending() const { return !pending_.payload.empty(); }
    bool sending_jpeg() const { return pending() && pending_.type==Type::Jpeg; }
    uint32_t generation() const { return protocol_?protocol_->generation():0; }
};
}
