#pragma once
#include "desktop/http.hpp"
#include <atomic>
#include <winhttp.h>

namespace robot::desktop::detail {
// The async request retains its own buffers through the final HANDLE_CLOSING.
// Production only supplies an HTTPS request. The test supplies an already-open
// HTTP request to its loopback listener to exercise the real WinHTTP callbacks.
struct Transfer final {
    using Kind=HttpKind;
    HINTERNET session{},conn{},req{};
    std::string body,response;
    std::array<char,32768> buffer{};
    Kind kind{};
    VoiceStatus outcome{VoiceStatus::Network};
    std::atomic<unsigned> refs{1};
    std::atomic<DWORD> status{};
    DWORD count{};
    Millis deadline{};
    bool post{};
    Transfer()=default;
    Transfer(const Transfer&)=delete;
    void send(std::string&& payload,std::string& token);
    std::optional<std::string> advance(Millis now);
    void close() noexcept;
private:
    ~Transfer();
    void release();
    static void CALLBACK callback(HINTERNET,DWORD_PTR,DWORD,void*,DWORD) noexcept;
};
}
