#include "desktop/desktop.hpp"
#include <algorithm>
#include <charconv>
#include <fstream>
#include <chrono>
#include <stdexcept>
#include <utility>

namespace robot::desktop {
namespace {
constexpr size_t max_calendar=2*1024*1024;
std::string upper(std::string s) {
    for(auto& c:s) if(c>='a' && c<='z') c=char(c-32);
    return s;
}
std::string unescape(std::string_view s) {
    std::string out;
    for(size_t i=0;i<s.size();++i) {
        char c=s[i];
        if(c=='\\' && i+1<s.size()) {
            c=s[++i];
            if(c=='n' || c=='N') c=' ';
        }
        if(uint8_t(c)>=32) out+=c;
    }
    return out;
}
int part(std::string_view s, size_t pos, size_t n) {
    int v=-1;
    auto p=s.data()+pos;
    if(!std::all_of(p,p+n,[](char c){return c>='0' && c<='9';})) return -1;
    auto r=std::from_chars(p,p+n,v);
    return r.ec==std::errc{} && r.ptr==p+n && v>=0 ? v : -1;
}
std::optional<time_t> parse_date(std::string_view value, const std::string& key) {
    bool utc=value.ends_with('Z');
    if(utc) value.remove_suffix(1);
    bool day=value.size()==8;
    if(!day && (value.size()!=15 || value[8]!='T')) return {};
    const bool date_only=key.ends_with(";VALUE=DATE") || key.find(";VALUE=DATE;")!=key.npos;
    if((utc && day) || (date_only && !day) || (day && key.find(";VALUE=DATE-TIME")!=key.npos)) return {};
    int y=part(value,0,4), m=part(value,4,2), d=part(value,6,2);
    int h=day?0:part(value,9,2), min=day?0:part(value,11,2), s=day?0:part(value,13,2);
    using namespace std::chrono;
    if(y<1970 || y>3000 || !year_month_day(year(y),month(unsigned(m)),std::chrono::day(unsigned(d))).ok()
       || h<0 || h>23 || min<0 || min>59 || s<0 || s>59) return {};
    std::tm t{}; t.tm_year=y-1900; t.tm_mon=m-1; t.tm_mday=d;
    t.tm_hour=h; t.tm_min=min; t.tm_sec=s; t.tm_isdst=-1;
    auto p=key.find(";TZID=");
    if(p!=std::string::npos) {
        if(utc) return {};
        p+=6;
        auto zone=key.substr(p,key.find(';',p)-p);
        std::erase(zone,'"');
        if(zone=="ASIA/SHANGHAI" || zone=="CHINA STANDARD TIME" || zone=="ASIA/HONG_KONG")
            return _mkgmtime64(&t)-8*3600;
        if(zone!="ETC/UTC" && zone!="UTC" && zone!="GMT") return {};
        utc=true;
    }
    time_t when=utc?_mkgmtime64(&t):_mktime64(&t);
    if(when<0) return {};
    return when;
}
uint64_t ticks(FILETIME t) { return uint64_t(t.dwHighDateTime)<<32 | t.dwLowDateTime; }
}
std::vector<Appointment> parse_ics(std::string_view bytes) {
    if(bytes.size()>max_calendar) throw std::invalid_argument("ICS exceeds 2 MiB");
    if(bytes.starts_with("\xef\xbb\xbf")) bytes.remove_prefix(3);
    std::vector<Appointment> out;
    std::optional<time_t> dt;
    std::string line, title;
    bool event=false, cancelled=false, all_day=false;
    unsigned nested=0;
    auto parse=[&] {
        auto pos=line.find(':');
        if(pos==std::string::npos) return;
        std::string key=upper(line.substr(0,pos));
        std::string_view value(line.data()+pos+1,line.size()-pos-1);
        auto field=key.substr(0,key.find(';'));
        if(field=="BEGIN") {
            if(event) ++nested;
            else if(value=="VEVENT") {
                event=true; cancelled=false; nested=0; title.clear(); dt.reset();
            }
        } else if(event) {
            if(field=="END" && nested) { --nested; return; }
            if(nested) return;
            if(field=="END" && value=="VEVENT") {
                if(!cancelled && dt && out.size()<4096) {
                    if(title.empty()) title="日程";
                    try { (void)wide(title); out.push_back({*dt,title,all_day}); }
                    catch(const std::invalid_argument&) {}
                }
                event=false;
            } else if(field=="DTSTART") {
                dt=parse_date(value,key); all_day=value.size()==8;
            } else if(field=="SUMMARY" && value.size()<=1024) title=unescape(value);
            else if(field=="STATUS" && value=="CANCELLED") cancelled=true;
        }
    };
    while(!bytes.empty()) {
        size_t end=bytes.find('\n');
        auto row=bytes.substr(0,end);
        bytes.remove_prefix(end==bytes.npos ? bytes.size() : end+1);
        if(row.ends_with('\r')) row.remove_suffix(1);
        if(row.starts_with(' ') || row.starts_with('\t')) line.append(row.substr(1));
        else { parse(); line.assign(row); }
        if(line.size()>16384) throw std::invalid_argument("ICS line too long");
    }
    parse();
    std::stable_sort(out.begin(),out.end(),[](auto& a,auto& b){return a.start<b.start;});
    return out;
}
std::vector<Appointment> read_calendar(const fs::path& file) {
    if(file.empty()) return {};
    if(!file.is_absolute() || _wcsicmp(file.extension().c_str(),L".ics") ||
       file.native().starts_with(L"\\\\") || GetDriveTypeW(file.root_path().c_str())!=DRIVE_FIXED)
        throw std::invalid_argument("select a local ICS file");
    std::ifstream f(file,std::ios::binary|std::ios::ate);
    if(!f || f.tellg()<0 || f.tellg()>std::streamoff(max_calendar))
        throw std::runtime_error("cannot read calendar");
    std::string data(size_t(f.tellg()),0);
    f.seekg(0);
    if(!f.read(data.data(),data.size())) throw std::runtime_error("incomplete calendar");
    return parse_ics(data);
}
std::string next_appointment(const std::vector<Appointment>& events, std::time_t now) {
    for(auto& e:events) {
        if(e.start+(e.all_day?86400:60)<=now) continue;
        tm local{};
        if(localtime_s(&local,&e.start)) continue;
        char label[40]{};
        strftime(label,sizeof(label),e.all_day?"%m/%d ":"%m/%d %H:%M ",&local);
        return std::string(label)+(e.all_day?"全天 ":"")+e.title;
    }
    return "暂无后续日程";
}
std::optional<SystemStatus> Monitor::poll(bool visible, Millis now) {
    if(!visible) { idle_=total_=due_=0; return {}; }
    if(now<due_) return {};
    due_=now+5000;
    MEMORYSTATUSEX m{}; m.dwLength=sizeof(m);
    FILETIME idle,kernel,user;
    if(!GetSystemTimes(&idle,&kernel,&user) || !GlobalMemoryStatusEx(&m)) return {};
    auto total=ticks(kernel)+ticks(user), rest=ticks(idle);
    auto dt=total-total_, di=rest-idle_;
    bool ready=total_ && dt && di<=dt;
    total_=total; idle_=rest;
    if(!ready) return {};
    return SystemStatus{uint8_t((dt-di)*100/dt),uint8_t(std::min<DWORD>(m.dwMemoryLoad,100))};
}
}
