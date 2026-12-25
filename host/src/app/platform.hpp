#pragma once
#include <windows.h>
#include <objbase.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace robot {
namespace fs=std::filesystem;
using Millis=uint64_t;
inline Millis now_ms() noexcept { return GetTickCount64(); }
std::wstring wide(std::string_view utf8);
std::string narrow(std::wstring_view text);
fs::path executable_dir();
#ifdef ROBOT_SINGLE
void prepare_embedded_runtime();
fs::path embedded_runtime();
#endif
fs::path data_dir();
void eco(bool idle) noexcept;
void wipe(std::string& s) noexcept;

class ComInit {
    HRESULT hr_;
public:
    explicit ComInit(DWORD apartment=COINIT_MULTITHREADED);
    ~ComInit();
    ComInit(const ComInit&)=delete;
};
struct Usage { double cpu, private_mib; };
class ProcessUsage {
    uint64_t last_ticks_{}, at_{};
public:
    ProcessUsage();
    Usage sample();
};
std::vector<fs::path> runtime_paths();
}
