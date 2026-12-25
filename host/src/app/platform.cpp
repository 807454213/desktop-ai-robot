#include "app/platform.hpp"
#include <objbase.h>
#include <psapi.h>
#include <stdexcept>
#include <algorithm>

namespace robot {
std::wstring wide(std::string_view input) {
    if(input.empty()) return {};
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,input.data(),int(input.size()),nullptr,0);
    if(!n) throw std::invalid_argument("invalid UTF-8");
    std::wstring s(n,0);
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,input.data(),int(input.size()),s.data(),n);
    return s;
}
std::string narrow(std::wstring_view input) {
    if(input.empty()) return {};
    int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,input.data(),int(input.size()),nullptr,0,nullptr,nullptr);
    if(!n) throw std::invalid_argument("invalid UTF-16");
    std::string s(n,0);
    WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,input.data(),int(input.size()),s.data(),n,nullptr,nullptr);
    return s;
}
static fs::path module_path(HMODULE h) {
    std::wstring buf(32768,L'\0');
    auto n=GetModuleFileNameW(h,buf.data(),DWORD(buf.size()));
    if(!n || n==buf.size()) throw std::runtime_error("cannot resolve module path");
    buf.resize(n); return buf;
}
fs::path executable_dir() {
#ifdef ROBOT_SINGLE
    return embedded_runtime();
#else
    return module_path(nullptr).parent_path();
#endif
}
fs::path data_dir() {
    std::wstring buf(32768,L'\0');
    DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",buf.data(),DWORD(buf.size()));
    if(!n || n>=buf.size()) throw std::runtime_error("LOCALAPPDATA missing");
    buf.resize(n);
    fs::path root=fs::path(buf)/L"RobotHost";
    if(!root.is_absolute()) throw std::runtime_error("invalid data path");
    fs::create_directories(root);
    return root;
}
std::vector<fs::path> runtime_paths() {
    std::vector<HMODULE> modules(256);
    DWORD cb=0;
    for(;;) {
        if(!EnumProcessModules(GetCurrentProcess(),modules.data(),DWORD(modules.size()*sizeof(HMODULE)),&cb))
            throw std::runtime_error("module enumeration failed");
        bool fits=cb<=modules.size()*sizeof(HMODULE);
        modules.resize(cb/sizeof(HMODULE));
        if(fits) break;
    }
    std::vector<fs::path> result;
    for(auto m: modules) {
        auto p=module_path(m);
        if(!_wcsicmp(p.filename().c_str(),L"onnxruntime.dll")) result.push_back(p);
    }
    return result;
}
void eco(bool idle) noexcept {
    THREAD_POWER_THROTTLING_STATE q{};
    q.Version=THREAD_POWER_THROTTLING_CURRENT_VERSION;
    q.ControlMask=THREAD_POWER_THROTTLING_EXECUTION_SPEED;
    q.StateMask=idle ? q.ControlMask : 0;
    SetThreadInformation(GetCurrentThread(),ThreadPowerThrottling,&q,sizeof(q));
    SetThreadPriority(GetCurrentThread(),idle ? THREAD_PRIORITY_BELOW_NORMAL : THREAD_PRIORITY_NORMAL);
}
void wipe(std::string& s) noexcept {
    if(!s.empty()) SecureZeroMemory(s.data(),s.size());
    s.clear();
}
ComInit::ComInit(DWORD apartment):hr_(CoInitializeEx(nullptr,apartment)) {
    if(FAILED(hr_)) throw std::runtime_error("COM initialization failed");
}
ComInit::~ComInit() { CoUninitialize(); }
static uint64_t ticks(FILETIME f) { return (uint64_t(f.dwHighDateTime)<<32)|f.dwLowDateTime; }
ProcessUsage::ProcessUsage() { sample(); }
Usage ProcessUsage::sample() {
    FILETIME created,ended,kernel,user;
    PROCESS_MEMORY_COUNTERS_EX mem{};
    mem.cb=sizeof(mem);
    if(!GetProcessTimes(GetCurrentProcess(),&created,&ended,&kernel,&user) ||
       !GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof(mem)))
        throw std::runtime_error("process counters unavailable");
    const auto now=now_ms(), t=ticks(kernel)+ticks(user);
    double cpu=0;
    if(at_ && now>at_)
        cpu=double(t-last_ticks_)/(100.0*(now-at_)*std::max<DWORD>(1,GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)));
    at_=now; last_ticks_=t;
    return {cpu,mem.PrivateUsage/1048576.0};
}
}
