#pragma once
#include "protocol/frame.hpp"
#include <memory>
#include <string>

namespace robot::wire {
class Winsock {
public:
    Winsock();
    ~Winsock();
    Winsock(const Winsock&)=delete;
};
class Stream {
public:
    enum class Kind { Tcp, Cdc };
    virtual ~Stream()=default;
    virtual Kind kind() const=0;
    // Positive byte count, zero for WOULD_BLOCK, negative for disconnect.
    virtual int read(uint8_t* dst,size_t n) noexcept=0;
    virtual int write(const uint8_t* src,size_t n) noexcept=0;
};
bool valid_ipv4(const std::string& ip);
std::unique_ptr<Stream> connect_tcp(const std::string& ip,uint16_t port,unsigned timeout_ms);
std::unique_ptr<Stream> adopt_tcp(uintptr_t socket);
std::unique_ptr<Stream> open_cdc(int com);
}
