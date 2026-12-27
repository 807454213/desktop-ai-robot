#pragma once
#include "core/control.hpp"
#include <mutex>
#include <atomic>
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "esp_attr.h"
#endif

namespace device {
class EdgeLatch {
#ifdef ESP_PLATFORM
    mutable portMUX_TYPE mux_=portMUX_INITIALIZER_UNLOCKED;
    bool pending_{};
public:
    void IRAM_ATTR raise() {
        portENTER_CRITICAL_ISR(&mux_);
        pending_=true;
        portEXIT_CRITICAL_ISR(&mux_);
    }
    bool load() const {
        portENTER_CRITICAL(&mux_);
        bool value=pending_;
        portEXIT_CRITICAL(&mux_);
        return value;
    }
    bool consume() {
        portENTER_CRITICAL(&mux_);
        bool value=pending_;
        pending_=false;
        portEXIT_CRITICAL(&mux_);
        return value;
    }
#else
    std::atomic<bool> pending_{};
public:
    void raise() { pending_=true; }
    bool load() const { return pending_.load(); }
    bool consume() { return pending_.exchange(false); }
#endif
};
struct Node {
    std::mutex lock;
    Control state;
    // Rising privacy and falling VBUS are latched even if they occur between two ticks.
    EdgeLatch cover_trip{}, usb_trip{};
    std::atomic<bool> shutting_down{}, screen_ok{};
    explicit Node(Calibration cal={}, int tz=480) : state(cal,tz) {}
    Media capture() {
        std::lock_guard guard(lock);
        if (cover_trip.load() || shutting_down.load()) return {};
        return state.media();
    }
};
using Pcm=std::array<uint8_t,pcm_length>;
struct Packet {
    View payload{};
    Type type{};
    int slot{-1};
};
class Mailbox {
    // At most one pending and one in-flight JPEG. Producer never overwrites a leased buffer.
    struct Image {
        uint8_t* ptr{};
        size_t len{};
        Media tag{};
        Ms at{};
        bool leased{}, purge{};
        void clear() {
            if (leased) { purge=true; return; } // TLS needs an unchanged buffer until release
            if (len) std::memset(ptr,0,len);
            len=0;
            purge=false;
        }
    };
    struct Sound {
        Pcm data;
        Media tag;
        Ms at;
    };
    std::array<Image,2> images_{};
    std::array<Sound,8> audio_{};
    int pending_{-1};
    size_t first_{}, count_{};
    std::mutex lock_;
public:
    void attach(std::span<uint8_t> buffers);
    bool jpeg(Media tag, View frame, Ms now);
    bool pcm(Media tag, View samples, Ms now);
    Packet take(Media current, Pcm& copy, Ms now);
    void release(Packet& packet);
    void discard();
};

class Vad {
    unsigned hang_{},floor_{},gain_{32768};
public:
    bool accept(View pcm);
    void condition(Pcm& data);
    unsigned floor() const { return floor_; }
    void reset() { hang_=floor_=0;gain_=32768; }
};
}
