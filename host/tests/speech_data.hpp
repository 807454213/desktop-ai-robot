#pragma once
#include "support.hpp"
#include <wincrypt.h>
#include <fstream>

namespace robot::test {
inline std::string b64(wire::View v) {
    DWORD n{};
    const DWORD flags=CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF;
    CHECK(CryptBinaryToStringA(v.data(),DWORD(v.size()),flags,nullptr,&n));
    std::string out(n,0);
    CHECK(CryptBinaryToStringA(v.data(),DWORD(v.size()),flags,out.data(),&n));
    out.resize(n);return out;
}
inline std::string stream_body(wire::View source) {
    std::string events=": keepalive\r\n\r\n";
    while(!source.empty()) {
        const auto bytes=source.first(std::min<size_t>(4877,source.size()));
        events+="id:1\r\nevent:result\r\ndata:{\"request_id\":\"test\",\"output\":{\"finish_reason\":\"null\",\"audio\":{\"data\":\"";
        events+=b64(bytes);events+="\",\"url\":\"\"}}}\r\n\r\n";
        source=source.subspan(bytes.size());
    }
    return events+"data: {\"request_id\":\"test\",\"output\":{\"finish_reason\":\"stop\",\"audio\":{\"data\":\"\",\"url\":\"https://example.invalid/ignored\"}}}\n\n";
}
inline std::string read_file(const fs::path& path) {
    std::ifstream f(path,std::ios::binary);
    return {std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()};
}
inline void save_file(const fs::path& path,std::string_view data) {
    std::ofstream f(path,std::ios::binary);f.write(data.data(),data.size());CHECK(f);
}
inline void save_file(const fs::path& path,wire::View data) {
    save_file(path,{reinterpret_cast<const char*>(data.data()),data.size()});
}
}
