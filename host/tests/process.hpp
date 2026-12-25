#pragma once
#include "support.hpp"
#include "app/resource.h"
#include <psapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <iomanip>
#include <fstream>

namespace robot::test {
struct Snapshot {
    Millis at{};
    uint64_t ticks{};
    double mib{},peak{};
    unsigned threads{},handles{};
};
class Process {
    HANDLE handle_{};
    DWORD pid_{};
    HWND hwnd_{};
    fs::path dir_;
public:
    static inline std::wstring test_desktop;
    explicit Process(const fs::path& package,bool duplicate=false,const wchar_t* program=L"RobotHost.exe") :dir_(package) {
        STARTUPINFOW si{}; si.cb=sizeof(si);si.dwFlags=STARTF_USESHOWWINDOW;si.wShowWindow=SW_HIDE;
        if(!test_desktop.empty()) si.lpDesktop=test_desktop.data();
        PROCESS_INFORMATION pi{};
        auto file=package/program;
        std::wstring cmd=L"\""+file.native()+L"\"";
        CHECK(CreateProcessW(file.c_str(),cmd.data(),nullptr,nullptr,FALSE,0,nullptr,
                             executable_dir().c_str(),&si,&pi));
        CloseHandle(pi.hThread);handle_=pi.hProcess;pid_=pi.dwProcessId;
        if(!duplicate) {
            auto until=now_ms()+8000;
            while(now_ms()<until && WaitForSingleObject(handle_,10)==WAIT_TIMEOUT) {
                auto w=FindWindowW(L"RobotHost.M1.Window",L"RobotHost");
                DWORD owner=0; GetWindowThreadProcessId(w,&owner);
                if(w && owner==pid_) { hwnd_=w;break; }
            }
            if(!hwnd_) {
                CloseHandle(handle_);handle_=nullptr;
                throw std::runtime_error("RobotHost did not create the tray window (already running?)");
            }
        }
    }
    Process(const Process&)=delete;
    ~Process() {
        if(handle_) {
            if(hwnd_ && WaitForSingleObject(handle_,0)==WAIT_TIMEOUT) {
                // A modal window may first consume WM_CLOSE. Close only the test
                // child, and only during cleanup after the actual deadline check.
                for(unsigned i=0;i<5 && IsWindow(hwnd_);++i) {
                    DWORD owner=0;GetWindowThreadProcessId(hwnd_,&owner);
                    if(owner!=pid_) break;
                    PostMessageW(hwnd_,WM_CLOSE,0,0);
                    if(WaitForSingleObject(handle_,900)!=WAIT_TIMEOUT) break;
                }
            }
            CloseHandle(handle_);
        }
    }
    void post(UINT message,WPARAM param) const {
        CHECK(WaitForSingleObject(handle_,0)==WAIT_TIMEOUT);
        CHECK(PostMessageW(hwnd_,message,param,0));
    }
    void menu(UINT item) const {post(WM_COMMAND,item);}
    void wait_exit(DWORD expected=0) {
        auto exit_state=WaitForSingleObject(handle_,8000);
        if(exit_state!=WAIT_OBJECT_0)
            std::cerr<<"Exit timeout pid="<<pid_<<" enabled="<<IsWindowEnabled(hwnd_)
                     <<" popup="<<(hwnd_!=GetLastActivePopup(hwnd_))<<" hung="<<IsHungAppWindow(hwnd_)<<"\n";
        CHECK(exit_state==WAIT_OBJECT_0);
        DWORD code=0; CHECK(GetExitCodeProcess(handle_,&code) && code==expected);
        hwnd_=nullptr;
    }
    void check_modules(bool local_speech=false,bool expect_no_sapi=false,const fs::path& embedded={}) const {
        HMODULE modules[512]{};
        DWORD bytes=0;
        CHECK(EnumProcessModules(handle_,modules,sizeof(modules),&bytes) && bytes<=sizeof(modules));
        unsigned ort=0,sherpa=0,jpeg=0;
        for(size_t i=0;i<bytes/sizeof(HMODULE);++i) {
            wchar_t path[4096]{};
            CHECK(GetModuleFileNameExW(handle_,modules[i],path,DWORD(std::size(path))));
            auto file=fs::path(path);
            auto name=file.filename().native();
            std::transform(name.begin(),name.end(),name.begin(),[](wchar_t c){return wchar_t(towlower(c));});
            if(name==L"onnxruntime.dll" || name==L"turbojpeg.dll" || name==L"sherpa-onnx-c-api.dll") {
                CHECK(fs::equivalent(file,(embedded.empty()?dir_:embedded)/name));
                if(name==L"onnxruntime.dll") { ++ort;std::cout<<"loaded: "<<narrow(file.native())<<"\n"; }
                else if(name==L"turbojpeg.dll") ++jpeg;
                else ++sherpa;
            }
            if(expect_no_sapi) CHECK(name!=L"sapi.dll" && name!=L"sapisvr.exe");
            for(auto token:{L"opencv",L"python",L"onnxruntime_providers",L"directml",L"electron"})
                CHECK(name.find(token)==name.npos);
        }
        CHECK(ort==1 && jpeg==1 && sherpa==unsigned(local_speech));
    }
    Snapshot sample() const {
        PROCESS_MEMORY_COUNTERS_EX mem{};
        mem.cb=sizeof(mem);
        CHECK(GetProcessMemoryInfo(handle_,reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),mem.cb));
        FILETIME c,e,k,u;
        CHECK(GetProcessTimes(handle_,&c,&e,&k,&u));
        auto time=[](FILETIME t){return (uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;};
        DWORD handles{}; CHECK(GetProcessHandleCount(handle_,&handles));
        auto snap=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);
        CHECK(snap!=INVALID_HANDLE_VALUE);
        THREADENTRY32 entry{};entry.dwSize=sizeof(entry);
        unsigned threads=0;
        if(Thread32First(snap,&entry)) do {
            if(entry.th32OwnerProcessID==pid_) ++threads;
        } while(Thread32Next(snap,&entry));
        CloseHandle(snap); CHECK(threads);
        return {now_ms(),time(k)+time(u),mem.PrivateUsage/1048576.,mem.PeakPagefileUsage/1048576.,threads,handles};
    }
};
class Report {
    std::string label_;
    const Process& process_;
    Snapshot first_,last_;
    unsigned max_threads_,max_handles_,samples_{1};
    double max_mib_,total_;
public:
    Report(const Process& p,std::string label):label_(std::move(label)),process_(p),first_(p.sample()),last_(first_),
        max_threads_(first_.threads),max_handles_(first_.handles),max_mib_(first_.mib),total_(first_.mib){}
    void sample(bool force=false) {
        if(!force && now_ms()<last_.at+200) return;
        last_=process_.sample();
        max_threads_=std::max(max_threads_,last_.threads);
        max_handles_=std::max(max_handles_,last_.handles);
        max_mib_=std::max(max_mib_,last_.mib);total_+=last_.mib; ++samples_;
    }
    void finish() {
        sample(true);
        double duration=std::max<Millis>(1,last_.at-first_.at)/1000.;
        double cpu=(last_.ticks-first_.ticks)/(100000.*duration*GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
        std::cout<<std::fixed<<std::setprecision(3)<<label_<<" seconds="<<duration<<" CPU="<<cpu
                 <<"% private_MiB(mean/last/max)="<<total_/samples_<<"/"<<last_.mib<<"/"<<max_mib_
                 <<" threads(last/max)="<<last_.threads<<"/"<<max_threads_
                 <<" handles(first/last/max)="<<first_.handles<<"/"<<last_.handles<<"/"<<max_handles_
                 <<" lifetime_peak_commit="<<last_.peak<<"\n";
    }
};
inline std::string log_text(const fs::path& dir) {
    std::ifstream f(dir/L"runtime.log");
    return {std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()};
}
inline int count_in(std::string_view s,std::string_view pattern) {
    int n=0; size_t p=0;
    while((p=s.find(pattern,p))!=s.npos) {++n;p+=pattern.size();}
    return n;
}
}
