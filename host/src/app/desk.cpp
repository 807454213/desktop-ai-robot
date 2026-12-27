#include "app/desk.hpp"
#include "desktop/desktop.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <netlistmgr.h>
#include <shellapi.h>
#include <commdlg.h>
#include <shobjidl.h>
#include <utility>
#include <bcrypt.h>
#include "../../../shared/update.hpp"
#include <wincrypt.h>
#include <wrl/client.h>

namespace robot::desk {
namespace {
using Json=nlohmann::json;
constexpr const char* labels[]={"任务进行中","任务已完成","任务失败","等待确认","新文件就绪","打印已完成",
    "有新消息","欢迎回来","暂时离开","该休息眼睛了","电脑持续高负载","日程即将开始","专注结束","夜深了"};
constexpr int faces[]={2,3,1,2,3,3,2,3,0,1,1,2,3,0};
static_assert(std::size(labels)==Count && std::size(faces)==Count && std::size(names)==Count);
void require(bool test){if(!test)throw std::invalid_argument("invalid option");}
int range(int v,int lo,int hi){require(v>=lo && v<=hi);return v;}
bool clean(const std::string& s,size_t n) {
    return s.size()<=n && s.find_first_of("\r\n\t")==s.npos &&
        std::none_of(s.begin(),s.end(),[](unsigned char c){return c<32;});
}
std::string b64(wire::View bytes) {
    DWORD size=0;
    if(bytes.empty() || !CryptBinaryToStringA(bytes.data(),DWORD(bytes.size()),CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,nullptr,&size))return {};
    std::string s(size,0);
    if(!CryptBinaryToStringA(bytes.data(),DWORD(bytes.size()),CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,s.data(),&size))return {};
    s.resize(size);return s;
}
bool network_matches(const std::string& saved) {
    using Microsoft::WRL::ComPtr;
    ComPtr<INetworkListManager> manager;
    ComPtr<IEnumNetworks> networks;
    if(FAILED(CoCreateInstance(CLSID_NetworkListManager,nullptr,CLSCTX_ALL,IID_PPV_ARGS(&manager))) ||
       FAILED(manager->GetNetworks(NLM_ENUM_NETWORK_CONNECTED,&networks)))return false;
    ComPtr<INetwork> item;ULONG got{};
    for(int i=0;i<16&&networks->Next(1,item.ReleaseAndGetAddressOf(),&got)==S_OK;i++) {
        BSTR name=nullptr;if(FAILED(item->GetName(&name)))continue;
        bool match=name && wide(saved)==name;SysFreeString(name);if(match)return true;
    }
    return false;
}
uint64_t number(FILETIME t){return (uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;}
}
bool codex_done(std::wstring_view payload) try{
    if(payload.size()>32767)return false;
    auto json=Json::parse(narrow(payload));
    return json.is_object()&&json.value("type","")=="agent-turn-complete";
}catch(...){return false;}
Hub& hub(){static Hub x;return x;}
void Hub::save(std::string_view key,const std::string& s) {
    store_->seal(scope_,key.data(),{reinterpret_cast<const uint8_t*>(s.data()),s.size()});
}
std::string Hub::get(std::string_view key) {
    auto v=store_->unseal(scope_,key.data());return {v.begin(),v.end()};
}
void Hub::config(std::string_view raw,bool persist) {
    auto j=raw.empty()?Json::object():Json::parse(raw);
    require(j.is_object());
    Config c;
    c.personality=range(j.value("style",0),0,3);
    c.quiet=range(j.value("quiet",-1),-1,23);
    c.rest=range(j.value("rest",0),0,180);
    require(c.rest==0 || c.rest>=5);
    c.present=j.value("present",false);c.discover=j.value("discover",false);
    c.restore=j.value("restore",false);
    c.bridge=j.value("bridge",false);c.voice=j.value("voice",false);
    c.memory=j.value("memory",false);c.multi=j.value("multi",false);
    c.presence=j.value("presence",false);c.cpu=j.value("cpu",false);c.calendar=j.value("calendar",false);
    c.app=j.value("app","");c.network=j.value("network","");
    require(clean(c.app,70)&&clean(c.network,96)&&c.app.find_first_of("\\/:*?\"<>|")==c.app.npos);
    auto rules=j.value("rules",Json::array());
    require(rules.is_array()&&(rules.empty()||rules.size()==Count));
    for(unsigned i=0;i<Count;++i) {
        auto& r=c.rules[i];
        r.face=faces[i];r.effect=2;
        if(!rules.empty()){
            auto& v=rules[i];require(v.is_object());
            r.effect=range(v.at("effect").get<int>(),0,3);
            r.face=range(v.at("face").get<int>(),0,4);
            r.text=v.at("text").get<std::string>();
            require(clean(r.text,72));
        }
    }
    auto previous=std::move(cfg_);cfg_=std::move(c);
    if(persist)try{save("desk.rules.1",options());}catch(...){cfg_=std::move(previous);throw;}
    if(!cfg_.bridge)tracked_.clear();
    if(persist && (cfg_.restore || previous.restore))checkpoint();
    if(!cfg_.memory && previous.memory)clear_media();
    if(!cfg_.presence){away_at_=last_seen_=0;seen_=false;}
    next_rest_=hot_since_=next_net_=0;total_=idle_=0;cpu_hot_=office_requested_=false;
    system_cpu_=-1;last_minute_=-1;queue_.clear();++rev_;
    if(window_)PostMessageW(window_,refresh,0,0);
}
std::string Hub::options(){
    Json rules=Json::array();
    for(auto& r:cfg_.rules)rules.push_back({{"text",r.text},{"effect",r.effect},{"face",r.face}});
    return Json{{"restore",cfg_.restore},{"style",cfg_.personality},{"quiet",cfg_.quiet},{"rest",cfg_.rest},{"bridge",cfg_.bridge},{"discover",cfg_.discover},{"present",cfg_.present},
        {"voice",cfg_.voice},{"memory",cfg_.memory},{"multi",cfg_.multi},{"presence",cfg_.presence},
        {"cpu",cfg_.cpu},{"calendar",cfg_.calendar},{"app",cfg_.app},{"network",cfg_.network},{"rules",rules}}.dump();
}
void Hub::clear_media(){
    preview_until_=mic_until_=0;mic_level_=0;
    std::fill(frame_.begin(),frame_.end(),0);std::fill(pcm_.begin(),pcm_.end(),0);
    frame_.clear();pcm_.clear();
    if(job_){wipe(job_->prompt);wipe(job_->jpeg);}
    if(service_ && (panel_>0||pattern_end_>now_ms()))panel_=7;
    job_.reset();cloud_wait_=false;wipe(reply_);++epoch_;
}
void Hub::close_web(){std::scoped_lock l(mu_);clear_media();}
void Hub::init(HWND w,desktop::Store& db,bool locked){
    std::scoped_lock l(mu_);window_=w;store_=&db;paused_=locked;since_=now_ms();profile(db.settings());
    if(cfg_.restore && mode_<2)recover();
}
void Hub::profile(const desktop::Settings& p) {
    std::scoped_lock l(mu_);
    if(!store_)return;
    bool changed=mode_!=unsigned(p.mode)||scope_!=p.scope();
    clear_media();queue_.clear();
    if(!changed)return;
    if(cfg_.restore){end_watch();checkpoint();}else end_watch();
    end_folder();tracked_.clear();
    disconnects_=low_events_=min_mv_=max_mv_=0;
    mode_=unsigned(p.mode);scope_=p.scope();
    events_.clear();emitted_.fill(0);last_event_.clear();missed_=0;focus_end_=0;
    last_seen_=away_at_=0;seen_=false;check_.clear();
    try{config(get("desk.rules.1"),false);check_=get("desk.check.1");}
    catch(...){config("",false);record("配置读取失败，已停用自动化");}
}
void Hub::pause(bool v){
    std::scoped_lock l(mu_);paused_=v;
    if(v){clear_media();queue_.clear();last_seen_=0;seen_=false;next_rest_=0;last_event_.clear();}
}
void Hub::protect(bool v){
    std::scoped_lock l(mu_);
    if(v!=privacy_){
        privacy_=v;clear_media();queue_.clear();
        seen_=false;last_seen_=away_at_=0;
    }
}
void Hub::report(unsigned flags,unsigned mv,int pan,int tilt){
    std::scoped_lock l(mu_);
    if(mv && !(flags&wire::Privacy)){
        if(!min_mv_ || mv<min_mv_)min_mv_=mv;
        max_mv_=std::max(mv,max_mv_);
    }
    if(!low_ && (flags&wire::LowPower))++low_events_;
    online_=true;sample_at_=now_ms();flags_=flags;mv_=mv;pan_=pan;tilt_=tilt;
    protect((flags&wire::Privacy)!=0);
    if(!low_ && (flags&wire::LowPower)){clear_media();queue_.clear();}
    low_=(flags&wire::LowPower)!=0;sound_=(flags&wire::HasSpeaker)!=0;playing_=(flags&wire::SoundBusy)!=0;
}
void Hub::offline(){
    std::scoped_lock l(mu_);
    if(online_)++disconnects_;
    online_=privacy_=low_=sound_=playing_=false;mv_=flags_=0;pan_=tilt_=0;
    service(false);clear_media();queue_.clear();seen_=false;last_seen_=0;
}
void Hub::sample(Usage u,unsigned level){
    std::scoped_lock l(mu_);perf_={u,level};
    auto now=now_ms();
    if(!frame_.empty()&&now>=preview_until_){std::fill(frame_.begin(),frame_.end(),0);frame_.clear();}
    if(!pcm_.empty()&&now>=mic_until_+30000){std::fill(pcm_.begin(),pcm_.end(),0);pcm_.clear();}
}
bool Hub::can_upgrade(){
    std::scoped_lock l(mu_);
    return service_&&allows_capture()&&!firmware_.empty()&&!playing_&&progress_<0;
}
void Hub::choose(HWND w){
    unsigned stamp{};
    std::wstring current;
    {std::scoped_lock l(mu_);if(!can_upgrade())return;stamp=epoch_;current=wide(firmware_);}
    wchar_t file[MAX_PATH]{};
    OPENFILENAMEW of{};of.lStructSize=sizeof(of);of.hwndOwner=w;of.lpstrFile=file;
    of.nMaxFile=MAX_PATH;of.lpstrFilter=L"RobotDevice.bin\0RobotDevice.bin\0\0";
    of.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_DONTADDTORECENT;
    if(!GetOpenFileNameW(&of))return;
    try{
        std::ifstream f(fs::path(file),std::ios::binary|std::ios::ate);
        auto n=f.tellg();require(n>=4096&&n<=std::streamoff(upgrade::maximum));
        wire::Bytes bytes(static_cast<size_t>(n));f.seekg(0);
        require(bool(f.read(reinterpret_cast<char*>(bytes.data()),n)) && upgrade::image(bytes));
        std::array<uint8_t,32> hash{};
        require(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,bytes.data(),ULONG(bytes.size()-32),hash.data(),32)>=0 &&
            std::equal(hash.begin(),hash.end(),bytes.end()-32));
        auto version=wide(reinterpret_cast<const char*>(bytes.data()+48));
        auto message=L"当前版本 "+current+L"  →  所选版本 "+version+L"\n"+file+
            L"\n\n仅更新备用应用分区，保留现有引导、字库和绑定。校验值不能证明来源。仅使用自己信任的同版 R2 应用。"
            L"\n请确认电源稳定、J8 开路、舵机和电池断开，再继续。传输期间禁止拔线。确认写入？";
        if(MessageBoxW(w,message.c_str(),L"USB 固件升级",MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING)!=IDYES)return;
        std::scoped_lock l(mu_);require(stamp==epoch_&&can_upgrade());
        candidate_=std::move(bytes);progress_=0;record("开始 USB 固件传输");
    }catch(...){MessageBoxW(w,L"文件校验未通过或设备状态已变化，未开始写入。",L"RobotHost",MB_ICONWARNING);}
}
wire::Bytes Hub::candidate(){
    std::scoped_lock l(mu_);
    return std::exchange(candidate_,{});
}
void Hub::progress(int value){
    std::scoped_lock l(mu_);
    if(value<0||value==100){
        last_event_=value<0?"未收到升级完成确认，请核对连接与启动版本":"应用已写入，安全断电重启后请核对版本";
        record(last_event_);PostMessageW(window_,announce,0,0);
    }
    progress_=value;
}
void Hub::service(bool ready){
    std::scoped_lock l(mu_);candidate_.clear();progress_=-1;service_=ready;panel_=-1;firmware_.clear();found_=false;pattern_end_=0;
}
void Hub::info(wire::View data){
    std::scoped_lock l(mu_);if(!service_||data.size()!=8)return;
    firmware_=std::to_string(data[0])+"."+std::to_string(data[1])+"."+std::to_string(data[2]);
    found_=wire::le32(data,4)!=0;
    if(!data[3])pattern_end_=0;
}
bool Hub::discover(){std::scoped_lock l(mu_);return service_&&cfg_.discover&&mode_<2&&!paused_&&!privacy_;}
int Hub::pattern(){
    std::scoped_lock l(mu_);
    auto code=std::exchange(panel_,-1);if(code>=1&&code<=6)pattern_end_=now_ms()+5000;
    return code;
}
void Hub::record(std::string text){
    if(events_.size()>=30)events_.pop_back();
    events_.emplace_front(now_ms(),std::move(text));
}
void Hub::emit(Trigger id,Millis now,const std::string& label) {
    if(paused_ || privacy_ || mode_>=2 || !store_)return;
    auto& r=cfg_.rules[id];if(!r.effect)return;
    const bool repeat=label.empty() && emitted_[id] && now-emitted_[id]<3000;
    if(repeat && id>Message)return;
    emitted_[id]=now;
    std::string text=r.text.empty()?labels[id]:r.text;
    if(r.text.empty() && cfg_.personality==2)text+="！";
    if(r.text.empty() && cfg_.personality==3)text="提示 · "+text;
    const auto public_text=text; // Process labels stay local even when speech is enabled.
    if(!label.empty())text+=" · "+label;
    record(text);
    if(repeat)return;
    SYSTEMTIME t{};GetLocalTime(&t);
    if((cfg_.quiet>=0 && (t.wHour>=cfg_.quiet || t.wHour<7)) || (cfg_.presence && away_at_ && id!=Return)){
        ++missed_;return;
    }
    if(id==Return && missed_){text+="，有 "+std::to_string(missed_)+" 条提醒";missed_=0;}
    last_event_=text;
    if(window_ && (!last_ping_||now-last_ping_>=2000)){last_ping_=now;PostMessageW(window_,announce,0,0);}
    if(online_ && r.effect>=2 && !low_) {
        if(queue_.size()>=6)queue_.pop_front();
        queue_.push_back({label.empty()?text:public_text,r.face,r.effect==3 && cfg_.personality!=1 && mode_==0,now+12000});
    }
}
Hub::~Hub(){end_watch();end_folder();}
void Hub::end_watch(){
    for(auto& w:watched_)CloseHandle(w.handle);
    watched_.clear();
}
namespace {
uint64_t born_at(HANDLE h){
    FILETIME born{},end{},kernel{},user{};
    return GetProcessTimes(h,&born,&end,&kernel,&user)?number(born):0;
}
}
void Hub::checkpoint() try {
    Json ids=Json::array();
    if(cfg_.restore)for(const auto& w:watched_)if(w.born)ids.push_back({w.pid,w.born});
    save("desk.watch.1",ids.dump());
}catch(...){record("无法保存进程恢复记录");}
void Hub::recover() try {
    auto raw=get("desk.watch.1");if(raw.empty())return;
    auto ids=Json::parse(raw);if(!ids.is_array()||ids.size()>8)return;
    watched_.reserve(8);
    for(const auto& pair:ids){
        DWORD pid=pair.at(0).get<DWORD>();
        auto born=pair.at(1).get<uint64_t>();
        if(!pid||!born||pid==GetCurrentProcessId())continue;
        auto process=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        if(!process)continue;
        if(born_at(process)!=born||WaitForSingleObject(process,0)!=WAIT_TIMEOUT){CloseHandle(process);continue;}
        watched_.push_back({process,pid,{},born});
    }
    if(!watched_.empty()){
        record("已恢复 "+std::to_string(watched_.size())+" 个进程提醒");
        PostMessageW(window_,refresh,0,0);
    }
    if(ids.size()!=watched_.size())checkpoint();
}catch(...){record("恢复记录不可用");}
std::wstring Hub::tray_summary(){
    std::scoped_lock l(mu_);
    if(privacy_||paused_||mode_>=2)return {};
    std::wstring s;
    auto n=watched_.size()+tracked_.size();
    if(n)s=std::to_wstring(n)+L" 个任务进行中";
    const auto now=now_ms();
    if(focus_end_>now)s+=(s.empty()?L"":L" · ")+std::to_wstring((focus_end_-now+59999)/60000)+L" 分钟专注";
    if(missed_)s+=(s.empty()?L"":L" · ")+std::to_wstring(missed_)+L" 条静默提醒";
    return s;
}
bool Hub::task(std::string_view message){
    std::scoped_lock l(mu_);
    if(!store_||!cfg_.bridge||privacy_||paused_||mode_>=2||message.size()>40)return false;
    const auto split=message.find(' ');
    if(split<1||split>24)return false;
    const auto id=message.substr(0,split),value=message.substr(split+1);
    if(id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")!=id.npos)return false;
    auto it=std::find_if(tracked_.begin(),tracked_.end(),[&](auto& t){return t.id==id;});
    auto now=now_ms();
    if(value=="done"||value=="failed"||value=="cancel"){
        if(it==tracked_.end())return false;
        tracked_.erase(it);
        if(value!="cancel")emit(value=="done"?Done:Failed,now,std::string(id));
        return true;
    }
    int pct=0;
    if(value=="waiting")pct=-1;
    else if(value!="start"){
        if(value.empty()||value.size()>3||value.find_first_not_of("0123456789")!=value.npos)return false;
        for(char c:value)pct=10*pct+c-'0';
        if(pct>100)return false;
    }
    if(it==tracked_.end()){
        if(tracked_.size()>=8)return false;
        tracked_.push_back({std::string(id),pct,now});
        emit(pct<0?Waiting:Working,now,std::string(id));
    }else{
        if(pct<0&&it->percent>=0)emit(Waiting,now,it->id);
        it->percent=pct;
    }
    return true;
}
void Hub::end_folder(){
    pending_.clear();folder_path_.clear();
    if(!directory_)return;
    CancelIoEx(directory_,&notice_);
    DWORD ignored{};GetOverlappedResult(directory_,&notice_,&ignored,TRUE);
    CloseHandle(notice_.hEvent);notice_={};
    CloseHandle(std::exchange(directory_,nullptr));
}
bool Hub::subscribe(){
    ResetEvent(notice_.hEvent);
    return ReadDirectoryChangesW(directory_,changes_.data(),DWORD(changes_.size()),FALSE,
        FILE_NOTIFY_CHANGE_FILE_NAME,nullptr,&notice_,nullptr)!=0;
}
void Hub::choose_folder(HWND w,unsigned stamp){
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileOpenDialog> picker;ComPtr<IShellItem> selected;
    if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&picker))))return;
    picker->SetTitle(L"选择一个本地文件夹。新增文件时提醒一次");
    picker->SetOptions(FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|FOS_DONTADDTORECENT);
    if(FAILED(picker->Show(w))||FAILED(picker->GetResult(&selected)))return;
    PWSTR raw{};
    if(FAILED(selected->GetDisplayName(SIGDN_FILESYSPATH,&raw)))return;
    fs::path path(raw);CoTaskMemFree(raw);
    watch_folder(path,stamp);
}
void Hub::watch_folder(const fs::path& path,unsigned stamp){
    std::scoped_lock l(mu_);if(stamp!=epoch_||mode_>=2||paused_||privacy_)return;
    if(!path.is_absolute()||GetDriveTypeW(path.root_path().c_str())!=DRIVE_FIXED){record("请选择本机磁盘中的文件夹");return;}
    HANDLE dir=CreateFileW(path.c_str(),FILE_LIST_DIRECTORY,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OVERLAPPED,nullptr);
    if(dir==INVALID_HANDLE_VALUE){record("无法打开所选目录");return;}
    end_folder();folder_path_=path;directory_=dir;notice_.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(!notice_.hEvent||!subscribe()){
        folder_path_.clear();
        if(notice_.hEvent)CloseHandle(notice_.hEvent);
        CloseHandle(std::exchange(directory_,nullptr));record("无法监听所选目录");return;
    }
    PostMessageW(window_,refresh,0,0);record("已开始等待新文件");
}
bool Hub::wants_shell(){
    std::scoped_lock l(mu_);return !cfg_.app.empty()&&mode_<2;
}
void Hub::event(unsigned id){
    std::scoped_lock l(mu_);
    if(cfg_.bridge && id<=Message)emit(Trigger(id),now_ms());
}
void Hub::activity(bool owner){
    std::scoped_lock l(mu_);
    if(!cfg_.presence || !owner || paused_ || mode_>=2 || privacy_)return;
    auto now=now_ms();
    if(!seen_){seen_=true;away_at_=0;emit(Return,now);}
    last_seen_=now;
}
void Hub::shell(HWND w) {
    std::scoped_lock l(mu_);
    if(cfg_.app.empty()||paused_||mode_>=2||privacy_||!IsWindow(w))return;
    DWORD id=0;GetWindowThreadProcessId(w,&id);
    if(!id || id==GetCurrentProcessId())return;
    auto h=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,id);
    if(!h)return;
    wchar_t path[1024];DWORD n=DWORD(std::size(path));auto ok=QueryFullProcessImageNameW(h,0,path,&n);CloseHandle(h);
    if(ok && !_wcsicmp(fs::path(path).filename().c_str(),wide(cfg_.app).c_str()))emit(Message,now_ms());
}
bool Hub::timer_needed(){
    std::scoped_lock l(mu_);
    return mode_<2 && (directory_||!watched_.empty()||missed_||cfg_.present||cfg_.rest||cfg_.presence||cfg_.cpu||cfg_.quiet>=0||!cfg_.network.empty()||focus_end_);
}
std::wstring Hub::toast(){std::scoped_lock l(mu_);return paused_||privacy_||mode_>=2?L"":wide(last_event_);}
void Hub::schedule(){
    std::scoped_lock l(mu_);
    if(paused_||mode_>=2||privacy_||!store_)return;
    auto now=now_ms();
    if(missed_ && (!cfg_.presence || !away_at_)){
        SYSTEMTIME t{};GetLocalTime(&t);
        if(cfg_.quiet<0 || (t.wHour<cfg_.quiet && t.wHour>=7)){
            last_event_="静默期间共 "+std::to_string(missed_)+" 条提醒，请查看任务记录";
            missed_=0; record(last_event_); PostMessageW(window_,announce,0,0);
            PostMessageW(window_,refresh,0,0);
        }
    }
    for(auto it=watched_.begin();it!=watched_.end();){
        auto state=WaitForSingleObject(it->handle,0);
        if(state==WAIT_TIMEOUT){++it;continue;}
        DWORD result{};
        bool ok=state==WAIT_OBJECT_0 && GetExitCodeProcess(it->handle,&result);
        auto label=it->label.empty()?"PID "+std::to_string(it->pid):it->label;
        CloseHandle(it->handle);it=watched_.erase(it);
        if(cfg_.restore)checkpoint();
        if(!ok) record("进程状态不可用 · "+label);
        else emit(result?Failed:Done,now,label);
        PostMessageW(window_,refresh,0,0);
    }
    if(directory_ && WaitForSingleObject(notice_.hEvent,0)==WAIT_OBJECT_0){
        DWORD n=0;
        bool ok=GetOverlappedResult(directory_,&notice_,&n,FALSE)!=FALSE && n>0;
        for(size_t off=0;ok && off+offsetof(FILE_NOTIFY_INFORMATION,FileName)<=n;){
            auto info=reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(changes_.data()+off);
            if(info->FileNameLength>n-off-offsetof(FILE_NOTIFY_INFORMATION,FileName) || info->FileNameLength%2){ok=false;break;}
            if(info->Action==FILE_ACTION_ADDED || info->Action==FILE_ACTION_RENAMED_NEW_NAME){
                fs::path name(std::wstring(info->FileName,info->FileNameLength/sizeof(wchar_t)));
                bool skip=name.has_parent_path() || name.empty() || name.native()[0]==L'~';
                for(auto ext:{L".tmp",L".part",L".crdownload",L".download",L".partial"})
                    skip|=!_wcsicmp(name.extension().c_str(),ext);
                if(!skip){
                    if(pending_.size()>=32){ok=false;break;}
                    pending_.push_back({folder_path_/name});
                }
            }
            if(!info->NextEntryOffset)break;
            off+=info->NextEntryOffset;
        }
        if(!ok || !subscribe()){
            end_folder();PostMessageW(window_,refresh,0,0);record("监听中断或目录变动过多，请重新选择");
        }
    }
    // Require two matching observations plus a successful open denying concurrent writes.
    // Never read content or publish a path.
    for(auto it=pending_.begin();it!=pending_.end();){
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if(!GetFileAttributesExW(it->path.c_str(),GetFileExInfoStandard,&a) ||
           (a.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_TEMPORARY))){
            it=pending_.erase(it);continue;
        }
        ULONGLONG size=(ULONGLONG(a.nFileSizeHigh)<<32)|a.nFileSizeLow;
        ULONGLONG stamp=(ULONGLONG(a.ftLastWriteTime.dwHighDateTime)<<32)|a.ftLastWriteTime.dwLowDateTime;
        if(it->seen&&size==it->size&&stamp==it->stamp){
            HANDLE h=CreateFileW(it->path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
                                 OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if(h!=INVALID_HANDLE_VALUE){
                CloseHandle(h);end_folder();emit(File,now);PostMessageW(window_,refresh,0,0);break;
            }
        }
        it->seen=true;it->size=size;it->stamp=stamp;++it;
    }
    if(cfg_.present){
        QUERY_USER_NOTIFICATION_STATE state{};
        if(SUCCEEDED(SHQueryUserNotificationState(&state))){
            if(state==QUNS_PRESENTATION_MODE){PostMessageW(window_,restrict_mode,2,0);return;}
            if(state==QUNS_RUNNING_D3D_FULL_SCREEN && mode_==0){PostMessageW(window_,restrict_mode,1,0);return;}
        }
    }
    if(focus_end_&&now>=focus_end_){focus_end_=0;emit(Focus,now);PostMessageW(window_,refresh,0,0);}
    if(cfg_.presence&&seen_&&now-last_seen_>60000){seen_=false;emit(Away,now);away_at_=now;}
    if(cfg_.rest) {
        LASTINPUTINFO input{sizeof(input),0};
        if(!GetLastInputInfo(&input)||DWORD(now)-input.dwTime>120000)next_rest_=0;
        else if(!next_rest_ || now>=next_rest_) {
            if(next_rest_)emit(Break,now);
            next_rest_=now+60000ull*cfg_.rest;
        }
    }
    if(cfg_.cpu){
        FILETIME idle,kernel,user;
        if(GetSystemTimes(&idle,&kernel,&user)){
            auto i=number(idle),s=number(kernel)+number(user);
            if(total_&&s>total_&&i>=idle_&&i-idle_<=s-total_)
                system_cpu_=int(100-(i-idle_)*100/(s-total_));
            idle_=i;total_=s;
            if(system_cpu_<90){hot_since_=0;cpu_hot_=false;}
            else if(!hot_since_)hot_since_=now;
            else if(!cpu_hot_&&now-hot_since_>=300000){cpu_hot_=true;emit(Busy,now);}
        }
    }
    if(cfg_.quiet>=0){
        SYSTEMTIME t{};GetLocalTime(&t);int minute=t.wHour*60+t.wMinute;
        if(minute==cfg_.quiet*60 && last_minute_!=minute)emit(Night,now);
        last_minute_=minute;
    }
    if(mode_==0&&!cfg_.network.empty()&&now>=next_net_){
        next_net_=now+60000;
        auto match=network_matches(cfg_.network);
        if(match&&!office_requested_)PostMessageW(window_,restrict_mode,1,0);
        office_requested_=match;
    }
}
void Hub::appointment(std::time_t when){
    std::scoped_lock l(mu_);if(!cfg_.calendar)return;
    auto delta=when-std::time(nullptr);
    if(delta>240 && delta<=300 && (!emitted_[Appointment]||now_ms()-emitted_[Appointment]>65000))emit(Appointment,now_ms());
}
bool Hub::voice(std::wstring_view s) {
    std::scoped_lock l(mu_);
    if(!cfg_.voice||mode_>=2||privacy_||paused_||!online_||low_)return false;
    while(!s.empty() && (s.back()==L'。'||s.back()==L'！'||s.back()==L' '))s.remove_suffix(1);
    WORD key=0;
    if(s==L"调高音量"||s==L"音量加")key=VK_VOLUME_UP;
    else if(s==L"调低音量"||s==L"音量减")key=VK_VOLUME_DOWN;
    else if(s==L"切换电脑静音")key=VK_VOLUME_MUTE;
    else if(s==L"播放暂停"||s==L"切换音乐播放") key=VK_MEDIA_PLAY_PAUSE;
    else if(s==L"下一首")key=VK_MEDIA_NEXT_TRACK;
    else if(s==L"上一首")key=VK_MEDIA_PREV_TRACK;
    else if(s==L"锁定电脑")return LockWorkStation()!=0;
    else if(s==L"打开计算器"||s==L"打开记事本"){
        wchar_t dir[MAX_PATH];auto n=GetSystemDirectoryW(dir,MAX_PATH);
        if(!n||n>=MAX_PATH)return false;
        auto app=fs::path(dir)/(s==L"打开计算器"?L"calc.exe":L"notepad.exe");
        return INT_PTR(ShellExecuteW(nullptr,L"open",app.c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
    } else return false;
    INPUT input[2]{};
    for(auto& i:input){i.type=INPUT_KEYBOARD;i.ki.wVk=key;i.ki.dwFlags=KEYEVENTF_EXTENDEDKEY;}
    input[1].ki.dwFlags|=KEYEVENTF_KEYUP;
    return SendInput(2,input,sizeof(INPUT))==2;
}
bool Hub::remember(){std::scoped_lock l(mu_);return cfg_.multi&&!paused_&&mode_<2&&!privacy_;}
bool Hub::allows_capture(){std::scoped_lock l(mu_);return online_&&!paused_&&!privacy_&&!low_&&mode_<2;}
void Hub::jpeg(wire::View data){
    std::scoped_lock l(mu_);auto now=now_ms();
    if(now>=preview_until_||now-last_capture_<450||!allows_capture()||data.size()>wire::jpeg_max)return;
    frame_.assign(data.begin(),data.end());++frame_id_;last_capture_=now;
}
bool Hub::meter(){std::scoped_lock l(mu_);return now_ms()<mic_until_&&allows_capture();}
void Hub::pcm(wire::View data){
    std::scoped_lock l(mu_);if(!meter()||data.size()!=wire::pcm_size)return;
    unsigned peak=0;
    for(size_t p=0;p<data.size();p+=2)peak=std::max(peak,unsigned(std::abs(int16_t(wire::le16(data,p)))));
    mic_level_=peak;last_voice_=now_ms();
    if(pcm_.size()+data.size()<=160000)pcm_.insert(pcm_.end(),data.begin(),data.end());
}
std::optional<Cue> Hub::pop(){
    std::scoped_lock l(mu_);if(!allows_capture())return {};
    while(!queue_.empty()){
        auto entry=std::move(queue_.front());queue_.pop_front();
        if(entry.expires>=now_ms())return entry;
    }
    return {};
}
std::optional<Question> Hub::take(){
    std::scoped_lock l(mu_);
    if(!job_)return {};
    return std::exchange(job_,{});
}
bool Hub::valid(unsigned epoch){
    std::scoped_lock l(mu_);return epoch_==epoch && !paused_&&!privacy_&&mode_<2&&cloud_wait_;
}
void Hub::answer(unsigned epoch,std::string s){
    std::scoped_lock l(mu_);
    if(valid(epoch)){reply_=std::move(s);cloud_wait_=false;}
}
std::string Hub::web(std::string_view data,bool editing,int& status) try {
    auto j=Json::parse(data);require(j.is_object());
    auto action=j.at("op").get<std::string>();
    std::scoped_lock l(mu_);
    status=409;
    if(!store_||paused_)return {};
    auto live=store_->settings();
    if(unsigned(live.mode)!=mode_||live.scope()!=scope_)return {};
    const bool read=action=="read";
    if(!read && (editing||j.value("epoch",0u)!=epoch_||j.value("rev",0u)!=rev_))return {};
    auto now=now_ms();
    if(mode_==2 || privacy_) {
        status=412;
        if(!read)return {};
        status=200;
        return Json{{"blocked",true},{"epoch",epoch_},{"rev",rev_},{"mode",mode_}}.dump();
    }
    status=412;
    if(action=="settings"){
        config(j.at("config").dump(),true);
    } else if(action=="check"){
        auto rows=j.at("checks");require(rows.is_array()&&rows.size()==8);
        for(auto& row:rows){
            require(row.is_object()&&row.size()==2&&clean(row.at("note").get<std::string>(),240));
            range(row.at("state").get<int>(),0,2);
        }
        auto s=rows.dump();save("desk.check.1",s);check_=s;++rev_;
    } else if(action=="watch"){
        const auto& field=j.at("pid");
        if(!field.is_number_unsigned()||field.get<uint64_t>()>MAXDWORD)return {};
        auto pid=field.get<DWORD>();if(pid==GetCurrentProcessId())return {};
        auto pos=std::find_if(watched_.begin(),watched_.end(),[&](auto& w){return w.pid==pid;});
        if(!pid)end_watch();
        else if(j.value("cancel",false)){
            if(pos==watched_.end())return {};
            CloseHandle(pos->handle);watched_.erase(pos);
        } else {
            if(pos!=watched_.end()||watched_.size()>=8)return {};
            auto name=j.value("label","");require(clean(name,42));
            watched_.reserve(8);
            auto process=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
            if(!process)return {};
            watched_.push_back({process,pid,std::move(name),born_at(process)});
            record("等待进程结束 · PID "+std::to_string(pid));
        }
        if(cfg_.restore)checkpoint();
        PostMessageW(window_,refresh,0,0);
    } else if(action=="cancelTask"){
        auto id=j.at("id").get<std::string>();
        if(id.find(' ')!=id.npos||!task(id+" cancel"))return {};
    } else if(action=="folder"){
        if(directory_){end_folder();PostMessageW(window_,refresh,0,0);}
        else PostMessageW(window_,folder,epoch_,0);
    } else if(action=="focus"){
        int minutes=range(j.at("minutes").get<int>(),0,180);
        focus_end_=minutes?now+60000ull*minutes:0;
        PostMessageW(window_,refresh,0,0);
    } else if(action=="panel"){
        if(!allows_capture() || !service_)return {};
        panel_=range(j.at("pattern").get<int>(),1,7);
    } else if(action=="preview"){
        if(!allows_capture())return {};
        preview_until_=now+30000;frame_.clear();
    } else if(action=="mic"){
        if(!allows_capture())return {};
        mic_until_=now+30000;mic_level_=0;pcm_.clear();
    } else if(action=="stop"){
        clear_media();
    } else if(action=="ask"){
        if(!live.cloud.enabled || cloud_wait_ || !cfg_.memory)return {};
        auto prompt=j.at("prompt").get<std::string>(),jpeg=j.value("jpeg","");
        require(!prompt.empty()&&clean(prompt,768));
        require(jpeg.empty()||(jpeg.size()<=420000 && jpeg.starts_with("/9j/") && jpeg.size()%4==0 &&
            jpeg.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+/=")==jpeg.npos));
        job_=Question{std::move(prompt),std::move(jpeg),epoch_};reply_.clear();cloud_wait_=true;
    } else if(action=="clear"){events_.clear();last_event_.clear();missed_=0;}
    else if(action=="test"){emit(Trigger(range(j.at("id").get<int>(),0,Count-1)),now);}
    else if(!read) {status=404;return {};}
    if(now>=preview_until_){std::fill(frame_.begin(),frame_.end(),0);frame_.clear();}
    if(now>=mic_until_+30000){std::fill(pcm_.begin(),pcm_.end(),0);pcm_.clear();}
    Json tasks=Json::array();
    for(auto& w:watched_)tasks.push_back({{"pid",w.pid},{"label",w.label}});
    for(auto& t:tracked_)tasks.push_back({{"id",t.id},{"pct",t.percent},{"minutes",(now-t.start)/60000}});
    Json log=Json::array();
    for(auto& [at,text]:events_)log.push_back({{"ago",(now-at)/1000},{"text",text}});
    Json state={{"mode",mode_},{"epoch",epoch_},{"rev",rev_},{"online",online_},{"low",low_},
        {"upgrade",progress_},{"service",service_},{"firmware",firmware_},{"found",found_},{"sound",sound_},{"playing",playing_},{"run",mv_},{"pan",pan_},{"tilt",tilt_},
        {"age",online_?(now-sample_at_)/1000:0},{"cpu",perf_.process.cpu},{"ram",perf_.process.private_mib},
        {"level",perf_.level},{"pc",system_cpu_},{"uptime",(now-since_)/1000},{"events",log},
        {"health",{{"disconnects",disconnects_},{"voltageDrops",low_events_},{"min_mV",min_mv_},{"max_mV",max_mv_}}},
        {"watch",!watched_.empty()},{"tasks",tasks},{"missed",missed_},{"directory",directory_!=nullptr},{"face",seen_},{"focus",focus_end_>now?(focus_end_-now+999)/1000:0},
        {"preview",now<preview_until_},{"frame",frame_id_},{"mic",now<mic_until_},
        {"peak",now-last_voice_<650?mic_level_:0},{"audio",pcm_.size()/2},
        {"ask",cloud_wait_},{"answer",reply_},{"cloud",live.cloud.enabled}};
    if(j.value("known",0u)!=rev_ || !read){
        state["config"]=Json::parse(options());
        state["checks"]=check_.empty()?Json::array():Json::parse(check_);
    }
    if(j.value("photo",false)&&!frame_.empty()&&now<preview_until_&&j.value("last",0u)!=frame_id_)
        state["jpeg"]=b64(frame_);
    if(j.value("listen",false)&&!pcm_.empty())state["pcm"]=b64(pcm_);
    if(j.value("logs",false)){
        std::ifstream input(data_dir()/L"runtime.log");
        std::deque<std::string> rows;
        for(std::string line;std::getline(input,line);){
            auto sep=line.find(' ');
            if(sep==line.npos || line.size()>140 || line.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyz.ABCDEFGHIJKLMNOPQRSTUVWXYZ_- ")!=line.npos)continue;
            rows.push_back(line.substr(sep+1));if(rows.size()>40)rows.pop_front();
        }
        state["logs"]=rows;
    }
    status=200;return state.dump();
} catch(...) {status=400;return {};}
}
