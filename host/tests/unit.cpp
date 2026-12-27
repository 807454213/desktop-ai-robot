#include <winsock2.h>
#include <sqlite3.h>
#include "support.hpp"
#include "audio/audio.hpp"
#include "behavior/state.hpp"
#include "desktop/store.hpp"
#include "app/desk.hpp"
#include <nlohmann/json.hpp>
#include "desktop/http.hpp"
#include "desktop/desktop.hpp"
#include "protocol/tls.hpp"
#include <algorithm>
#include <deque>
#include <fstream>

using namespace robot;
using namespace robot::wire;
using robot::test::rejects;
namespace {
void frames() {
    Frame f{Type::Event,0x78563412,3,0xffeeddcc,{uint8_t(Event::Talk)}};
    auto one=encode(f);
    CHECK(one==Bytes{0x52,0x42,1,6,0,0,24,0,0x12,0x34,0x56,0x78,3,0,0,0,
                     0xcc,0xdd,0xee,0xff,1,0,0,0,1});
    auto two=encode({Type::Ping,9,2,99,{}});
    auto three=encode({Type::Pcm,9,3,100,Bytes(640,88)});
    Bytes batch=one;
    batch.insert(batch.end(),two.begin(),two.end());
    batch.insert(batch.end(),three.begin(),three.end());
    for(size_t split=0;split<=batch.size();++split) {
        Decoder decoder;
        std::vector<Bytes> got;
        auto sink=[&](Frame&& x){got.push_back(encode(x));};
        decoder.feed(View(batch).first(split),sink);
        decoder.feed(View(batch).subspan(split),sink);
        CHECK(got==std::vector<Bytes>{one,two,three});
    }
    size_t count=0;
    Decoder d;
    for(auto x:batch) d.feed({&x,1},[&](Frame&&){++count;});
    CHECK(count==3);
    auto broken=[](Bytes b){rejects([&]{Decoder x;x.feed(b,[](Frame&&){});});};
    for(auto pos:{0,2,3,4,6,20}) { auto x=one; x[pos]=0xff; broken(x); }
    auto media=one; media[3]=uint8_t(Type::Jpeg); put32(media,20,131073); broken(media);
    put32(media,20,UINT32_MAX); broken(media);
    put32(three,20,639); broken(three);
    auto max=encode({Type::Jpeg,2,5,44,Bytes(jpeg_max)});
    d.feed(max,[&](Frame&& x){CHECK(x.data.size()==jpeg_max);++count;});
    CHECK(count==4);
    Session seq(10);
    auto first=seq.make(Type::Hello,UINT32_MAX);
    CHECK(seq.accept(first) && !seq.accept(first));
    CHECK(!seq.accept({Type::Ping,9,999,3,{}}));
    CHECK(seq.accept(seq.make(Type::Ping,uint64_t(UINT32_MAX)+1)));
    MotionLease lease; lease.update(11,1200);
    CHECK(lease.active(11,1499) && !lease.active(11,1500) && !lease.active(9,1201));
    lease.stop(); CHECK(!lease.active(11,1234));
    CHECK(track(13000,-9000)==Bytes{3,0x70,0x17,0x30,0xf8});
}
void calendar() {
    auto events=desktop::parse_ics(
        "\xef\xbb\xbf" "BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nDTSTART;TZID=Asia/Shanghai:20260512T113000\r\n"
        "SUMMARY:中文\\,项\r\n 目\\;A\\n会\r\n\t议\r\nBEGIN:VALARM\r\nSUMMARY:无关\r\nEND:VALARM\r\nEND:VEVENT\r\n"
        "BEGIN:VEVENT\nDTSTART:20260512T023000Z\nSUMMARY:早\nEND:VEVENT\n"
        "BEGIN:VEVENT\nDTSTART;VALUE=DATE:20260229\nSUMMARY:无效\nEND:VEVENT\n"
        "BEGIN:VEVENT\nDTSTART:20260329T120000Z\nSTATUS:CANCELLED\nEND:VEVENT\n"
        "BEGIN:VEVENT\nDTSTART;VALUE=DATE:20260518\nSUMMARY:节日\nEND:VEVENT\nEND:VCALENDAR");
    CHECK(events.size()==3);
    CHECK(events[0].title=="早" && events[1].title=="中文,项目;A 会议");
    CHECK(events[2].all_day && events[1].start-events[0].start==3600);
    CHECK(desktop::next_appointment(events,events[0].start).ends_with("早"));
    CHECK(desktop::parse_ics("BEGIN:VEVENT\nDTSTART;VALUE=DATE:20260512T081530Z\nEND:VEVENT").empty());
    CHECK(desktop::parse_ics("BEGIN:VEVENT\nDTSTART;VALUE=DATE-TIME:20260512\nEND:VEVENT").empty());
    rejects([]{(void)desktop::parse_ics(std::string(2*1024*1024+1,'A'));});
    desktop::Monitor mon;
    CHECK(!mon.poll(false,10) && !mon.poll(true,20) && !mon.poll(true,5019));
}
void day_simulation(bool continuous_overload) {
    Behavior b;
    b.connect(false,false);
    size_t active=0, blocked=0, dropped=0;
    for(unsigned sec=0;sec<86400;++sec){
        Millis t=1000ULL*(sec+1);
        const auto offset=sec%3600;
        if(sec%864==0){b.disconnect();CHECK(b.blocked());++dropped;}
        if(sec%864==2)b.connect(false,false);
        b.mode(offset<1200?Mode::Home:offset<2400?Mode::Office:Mode::Meeting);
        b.lock(sec%600<60);b.sleep(sec%3600>3500);
        b.privacy(sec%301<30);b.low_power(sec%129<5);
        // 0.25% is still above the 0.20% stopped budget. Keep that
        // overload case and exercise recovery separately under real idle load.
        const double cpu=offset<70?12.0:(!continuous_overload&&b.blocked()?.10:.25);
        b.observe(t,{cpu,18},false,false);
        if(sec%7==0)b.seen(t);
        const auto p=b.policy(t);
        if(b.blocked()){
            ++blocked;
            CHECK(!p.sound&&!p.audio&&!p.fps&&!p.identify&&!p.motion&&!b.listen(t));
        }else{
            ++active;
            CHECK(p.fps<=5);
            if(p.mode!=Mode::Home)CHECK(!p.motion&&!p.sound);
            if(sec%129<5)CHECK(!p.motion);
        }
    }
    std::cout<<"24 h policy: active="<<active<<" blocked="<<blocked<<" disconnects="<<dropped<<"\n";
    CHECK(dropped==100);
    if(continuous_overload)CHECK(b.level()==4 && active<100 && blocked>86300);
    else CHECK(active>20000&&blocked>20000);
}
void state() {
    day_simulation(true);
    day_simulation(false);
    Behavior b; CHECK(b.blocked() && !b.track(10,.1f,.2f));
    b.connect(false,false); CHECK(b.policy(100).fps==1);
    b.seen(200);
    CHECK(b.policy(300).fps==5 && b.policy(300).identify);
    CHECK(b.track(300,1,0)->pan==3000);
    CHECK(b.track(300,.5f,.5f,{1700,-900})->pan==1700);
    CHECK(b.track(300,.5f,.5f,{1700,-900})->tilt==-900);
    CHECK(b.track(300,1,0,{5900,2900})->pan==6000);
    CHECK(b.track(300,0,1,{-5900,-1900})->tilt==-2000);
    b.lock(true); CHECK(!b.may_connect() && b.blocked() && !b.listen(310));
    b.lock(false); b.sleep(true); CHECK(!b.may_connect()); b.sleep(false);
    b.privacy(true); CHECK(!b.track(350,.4f,.3f) && b.policy(350).fps==0);
    b.privacy(false); b.mode(Mode::Office);
    CHECK(b.listen(400) && !b.policy(400).motion && !b.policy(400).sound && !b.policy(400).fps);
    b.mode(Mode::Meeting); CHECK(!b.listening() && !b.listen(420));
    b.mode(Mode::Home); b.low_power(true); CHECK(!b.policy(430).motion);
    b.low_power(false); b.speaking(true); CHECK(!b.listen(440)); b.speaking(false);
    b.stop(); CHECK(b.blocked()); b.resume(); CHECK(!b.blocked());
    b.seen(1000);
    for(int t=1000;t<16000;t+=1000) b.observe(t,{10,50},false,false);
    CHECK(!b.level());
    for(int step=0;step<4;++step) {
        Millis t=16000+15000*step;
        if(step) for(int dt:{10000,5000}) b.observe(t-dt,{10,50},false,false);
        b.observe(t,{10,50},false,false); b.seen(t);
        CHECK(b.level()==step+1);
        const uint8_t fps[]={5,2,1,0}; CHECK(b.policy(t).fps==fps[step] && !b.policy(t).identify);
    }
    CHECK(b.blocked());
    Behavior other; other.connect(false,false);
    other.observe(10,{0,8},false,true); CHECK(other.level()==1);
    other.observe(1000,{0,8},false,false); other.disconnect(); CHECK(other.blocked());
}
void voice() {
    using namespace robot::audio;
    CHECK(route(L"帮我设置五分钟倒计时。")==Command{Action::Timer,300});
    CHECK(route(L"倒计时 30 秒")==Command{Action::Timer,30});
    CHECK(route(L"下午三点半的闹钟")==Command{Action::Alarm,930});
    CHECK(route(L"闹钟07:05")==Command{Action::Alarm,425});
    CHECK(route(L"开启静音").action==Action::Mute);
    CHECK(route(L"查状态").action==Action::Status);
    CHECK(route(L"闹钟25:00")==Command{} && route(L"倒计时0秒")==Command{});
    CHECK(route(L"执行命令并切换静音")==Command{} && route(L"禁止静音")==Command{});
}
void async_http(desktop::Store& db) {
    // Never disable certificate validation, never use a real endpoint or key.
    // The listener accepts TCP only. No TLS handshake can complete.
    Winsock ws;
    struct Server {
        SOCKET s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        ~Server(){closesocket(s);}
    } server;
    CHECK(server.s!=INVALID_SOCKET);
    sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    CHECK(!bind(server.s,reinterpret_cast<const sockaddr*>(&addr),sizeof(addr)) && !listen(server.s,2));
    int len=sizeof(addr);
    CHECK(!getsockname(server.s,reinterpret_cast<sockaddr*>(&addr),&len));
    auto url=L"https://127.0.0.1:"+std::to_wstring(ntohs(addr.sin_port))+L"/test";
    desktop::Settings c;
    c.cloud={true,url,"test",1,1};
    db.save(c,std::string_view("non-billable-test"));
    desktop::Http req;
    CHECK(req.ask(db,c,"本机测试") && req.active());
    WSAPOLLFD p{server.s,POLLRDNORM,0};
    CHECK(WSAPoll(&p,1,1500)>0);
    SOCKET conn=accept(server.s,nullptr,nullptr);CHECK(conn!=INVALID_SOCKET);
    CHECK(!req.poll(now_ms()));
    auto timed_out=req.poll(now_ms()+8001);
    CHECK(timed_out && timed_out->empty() && !req.active());
    closesocket(conn);
    CHECK(!req.ask(db,c,"额度已用完"));
    CHECK(req.weather(url));req.cancel();CHECK(!req.active());
    db.save(c,std::string_view{});
    CHECK(!db.has(c.scope(),"api"));
}
void workspace(const fs::path& root){
    using J=nlohmann::json;
    desktop::Store db(root);
    CHECK(desk::codex_done(LR"({"type":"agent-turn-complete"})"));
    CHECK(!desk::codex_done(LR"({"type":"other"})")&&!desk::codex_done(L"bad"));
    desktop::Cloud service;service.model="test";
    auto turns=J::parse(desktop::question_json(service,"second","",{{"first","answer"}}));
    CHECK(turns["messages"].size()==3&&turns["messages"][1]["role"]=="assistant");
    auto image=J::parse(desktop::question_json(service,"inspect","/9j/2Q==",{}));
    CHECK(image["messages"].size()==1&&image["messages"][0]["content"][1]["image_url"]["url"]=="data:image/jpeg;base64,/9j/2Q==");
    desk::Hub h;h.init(nullptr,db,false);
    auto call=[&](J j,int expected=200){
        int status{};auto out=h.web(j.dump(),false,status);CHECK(status==expected);
        return out.empty()?J::object():J::parse(out);
    };
    auto state=call({{"op","read"}});
    CHECK(!h.timer_needed()&&!h.pop()&&!h.remember());
    auto change=[&](std::string op,J extras=J::object(),int expected=200){
        extras["op"]=op;extras["epoch"]=state.at("epoch");extras["rev"]=state.at("rev");
        return call(extras,expected);
    };
    change("mic",{},412);change("preview",{},412);change("panel",{{"pattern",1}},412);
    {
        const auto dir=std::filesystem::absolute(root/L"drop");
        std::filesystem::create_directories(dir);
        h.watch_folder(dir,state.at("epoch").get<unsigned>());
        CHECK(h.timer_needed());
        {std::ofstream tmp(dir/L"incoming.crdownload");tmp<<"skip";}
        Sleep(60);h.schedule();h.schedule();
        CHECK(call({{"op","read"}}).at("directory")==true);
        const auto path=dir/L"finished.dat";
        auto f=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
                           nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        CHECK(f!=INVALID_HANDLE_VALUE);
        DWORD n{};CHECK(WriteFile(f,"data",4,&n,nullptr));
        Sleep(50);h.schedule();h.schedule();
        CHECK(call({{"op","read"}}).at("directory")==true);
        CloseHandle(f);
        for(int i=0;i<20&&h.timer_needed();++i){Sleep(10);h.schedule();}
        CHECK(!h.timer_needed() && !call({{"op","read"}}).at("directory").get<bool>());
        auto record=call({{"op","read"}}).at("events");
        CHECK(record.size()>=2 && record.dump().find("finished.dat")==std::string::npos);
        state=change("clear");
    }
    change("watch",{{"pid",GetCurrentProcessId()}},412);
    change("watch",{{"pid",uint64_t(1)<<32}},412);
    change("watch",{{"pid",-1}},412);
    change("watch",{{"pid",1},{"cancel",true}},412);
    CHECK(!h.task("job start"));
    auto config=state.at("config");config["bridge"]=true;config["restore"]=true;config["multi"]=true;
    config["rules"][1]["text"]="build finished";
    state=change("settings",{{"config",config}});CHECK(h.remember());
    {
        wchar_t self[32768]{};
        CHECK(GetModuleFileNameW(nullptr,self,32768));
        STARTUPINFOW si{};si.cb=sizeof(si);PROCESS_INFORMATION pi{};
        wchar_t args[]=L"unit --watch-probe";
        CHECK(CreateProcessW(self,args,nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi));
        CloseHandle(pi.hThread);
        state=change("watch",{{"pid",pi.dwProcessId},{"label","secret-name"}});
        desk::Hub copy;copy.init(nullptr,db,false);
        int status{};
        auto snapshot=J::parse(copy.web(R"({"op":"read"})",false,status));
        CHECK(snapshot["tasks"].size()==1&&snapshot["tasks"][0]["pid"]==pi.dwProcessId);
        CHECK(snapshot.dump().find("secret-name")==std::string::npos);
        CHECK(WaitForSingleObject(pi.hProcess,5000)==WAIT_OBJECT_0);
        CloseHandle(pi.hProcess);
        desk::Hub expired;expired.init(nullptr,db,false);
        CHECK(expired.tray_summary().empty());
        state=change("watch",{{"pid",0}});
    }
    h.report(wire::Running|wire::UsbValid,4023,100,-100);h.service(true);
    h.info(Bytes{0,2,2,0,123,1,168,192});CHECK(h.can_upgrade());
    state=change("panel",{{"pattern",6}});CHECK(h.pattern()==6);
    state=change("preview");h.jpeg(Bytes{0xff,0xd8,0xff,0xd9});
    state=change("mic");CHECK(h.meter());
    for(int i=0;i<260;i++)h.pcm(Bytes(640,8));
    state=call({{"op","read"},{"listen",true},{"photo",true}});
    CHECK(state.at("audio")==80000&&state.at("pcm").is_string()&&state.at("jpeg")=="/9j/2Q==");
    CHECK(state.at("run")==4023&&state.at("firmware")=="0.2.2");
    h.event(desk::Done);h.event(desk::Done);
    auto cue=h.pop();CHECK(cue&&cue->text=="build finished"&&!cue->speak&&!h.pop());
    CHECK(state.at("health").at("min_mV")==4023);
    CHECK(!h.task("a! 60")&&!h.task("job 101")&&!h.task("job done"));
    CHECK(h.task("job start")&&h.task("job 23")&&h.task("job waiting"));
    state=call({{"op","read"}});CHECK(state.at("tasks").at(0).at("pct")==-1);
    CHECK(h.task("job 80")&&!h.tray_summary().empty());
    state=change("cancelTask",{{"id","job"}});CHECK(state.at("tasks").empty());
    CHECK(h.task("build 52")&&h.task("build done")&&!h.task("build done"));
    h.report(wire::Privacy,4000,0,0);CHECK(!h.task("job 52"));
    auto hidden=call({{"op","read"},{"listen",true},{"photo",true}});
    CHECK(hidden.at("blocked")==true&&!hidden.contains("events")&&!hidden.contains("pcm")&&!hidden.contains("config"));
    CHECK(!h.can_upgrade()&&!h.meter());change("preview",{},409);
    h.report(wire::Running,4000,0,0);
    state=call({{"op","read"},{"listen",true},{"photo",true}});
    CHECK(!state.contains("pcm")&&!state.contains("jpeg"));
    db.set_mode(Mode::Office);h.profile(db.settings());
    state=call({{"op","read"}});CHECK(state.at("config").at("bridge")==false&&state.at("events").empty());
    db.set_mode(Mode::Home);h.profile(db.settings());CHECK(h.remember());
    h.pause(true);call({{"op","read"}},409);h.pause(false);
    h.report(wire::LowPower,3490,0,0);h.report(wire::LowPower,3490,0,0);
    h.offline();CHECK(!h.can_upgrade());
    auto health=call({{"op","read"}}).at("health");
    CHECK(health["disconnects"]==1 && health["voltageDrops"]==1 && health["min_mV"]==3490);
}
void database(const fs::path& root) {
    fs::create_directories(root);
    {
        desktop::Store db(root);
        auto a=db.settings();
        CHECK(!a.cloud.enabled && !a.tts && !a.office_profile);
        // Seed only this isolated fixture using the pre-speaker preference name.
        sqlite3* legacy{};
        CHECK(sqlite3_open(narrow((root/L"memory.db").native()).c_str(),&legacy)==SQLITE_OK);
        const int inserted=sqlite3_exec(legacy,
            R"(INSERT INTO pref(scope,k,v) VALUES(1,'prefs','{"tts":true,"port":7432}'))",
            nullptr,nullptr,nullptr);
        CHECK(sqlite3_close(legacy)==SQLITE_OK && inserted==SQLITE_OK);
        a=db.settings();
        CHECK(a.port==7432 && !a.tts);
        a.tts=true;
        db.save(a);
        CHECK(db.settings().tts && !db.settings(Mode::Office).tts);
        auto stale=a;
        db.set_mode(Mode::Office);
        stale.port=7700;
        db.save(stale);
        CHECK(db.settings().mode==Mode::Office && !db.settings().tts);
        db.set_mode(Mode::Home);
        a.tts=false;
        db.save(a);
        CHECK(!db.settings().tts && db.settings().port==7432);
        desktop::Http request;
        CHECK(!request.ask(db,a,"hello") && !request.active());
        CHECK(!desktop::safe_url(L"http://example.invalid") && !desktop::safe_url(L"https://secret@local/"));
        CHECK(desktop::safe_url(L"https://example.invalid/v1/chat/completions"));
        CHECK(desktop::short_answer(R"({"choices":[{"message":{"content":"回复"}}]})")=="回复");
        CHECK(desktop::short_answer("not json").empty());
        CHECK(desktop::temperature(R"({"current":{"temperature_2m":20.2}})")=="20 °C");
        a.ip="127.0.0.1"; a.calendar=L"C:\\日历.ics"; db.save(a);
        db.set_mode(Mode::Office);
        CHECK(db.settings().ip.empty() && db.settings().calendar.empty());
        db.set_mode(Mode::Meeting);
        CHECK(db.settings().office_profile);
        db.set_mode(Mode::Home);
        CHECK(db.settings().calendar==a.calendar);
        std::string s="unit-secret-not-plaintext";
        Bytes raw(s.begin(),s.end());
        db.seal(1,"secret",raw);
        CHECK(db.unseal(1,"secret")==raw && db.unseal(2,"secret").empty());
        CHECK(db.reserve(202611,100,60) && !db.reserve(202611,100,60));
        CHECK(db.reserve(202612,100,80) && !db.reserve(202610,100,5));
    }
    std::ifstream in(root/"memory.db",std::ios::binary);
    std::string bytes{std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>()};
    CHECK(!bytes.empty() && bytes.find("unit-secret-not-plaintext")==std::string::npos);
    CHECK(bytes.find(R"("tts":true)")!=std::string::npos);
    CHECK(bytes.find(R"("device_tts":false)")!=std::string::npos);
    std::cout<<"Legacy PC voice permission isolated; home device speech opt-in, revoke, office mute OK\n";
}
struct InMemory final:Stream {
    std::deque<uint8_t>& in;
    std::deque<uint8_t>& out;
    Kind type;
    InMemory(std::deque<uint8_t>& a,std::deque<uint8_t>& b,Kind k):in(a),out(b),type(k){}
    Kind kind() const override {return type;}
    int read(uint8_t* p,size_t n) noexcept override {
        n=std::min({in.size(),n,size_t(13)});
        for(size_t i=0;i<n;++i){p[i]=in.front();in.pop_front();}
        return int(n);
    }
    int write(const uint8_t* p,size_t n) noexcept override {
        n=std::min(n,size_t(23));
        out.insert(out.end(),p,p+n);return int(n);
    }
};
void tls() {
    Identity client(Identity::Role::Host), server(Identity::Role::Device);
    Identity restored(Identity::Role::Host,client.private_key()); CHECK(restored.fingerprint()==client.fingerprint());
    auto run=[&](bool pairing,Stream::Kind kind,bool bad_client,bool bad_server) {
        std::deque<uint8_t> a,b;
        auto want_client=client.fingerprint(),want_server=server.fingerprint();
        if(bad_client) want_client[0]^=1;
        if(bad_server) want_server[0]^=1;
        Tls left(std::make_unique<InMemory>(a,b,kind),client,pairing?View{}:View(want_server),pairing);
        Tls right(std::make_unique<InMemory>(b,a,kind),server,pairing?View{}:View(want_client),pairing);
        for(int i=0;i<256;++i) {
            auto ok=left.handshake();
            if(right.handshake() && ok) {
                CHECK(left.peer()==server.fingerprint() && right.peer()==client.fingerprint());
                if(pairing) CHECK(left.pairing_code()==right.pairing_code());
                auto hello=encode(Frame{Type::Hello,32,1,0,{}});
                left.send(hello); Bytes out(24);
                CHECK(right.receive(out)==24 && hello==out);
                return;
            }
        }
        throw std::runtime_error("handshake stalled");
    };
    run(false,Stream::Kind::Tcp,false,false);
    run(true,Stream::Kind::Cdc,false,false);
    rejects([&]{run(true,Stream::Kind::Tcp,false,false);});
    rejects([&]{run(false,Stream::Kind::Tcp,true,false);});
    rejects([&]{run(false,Stream::Kind::Tcp,false,true);});
}
}
int main(int argc,char** argv) try {
    if(argc==2 && std::string_view(argv[1])=="--watch-probe"){Sleep(1600);return 0;}
    frames(); std::cout<<"frame OK\n"; calendar(); std::cout<<"ICS OK\n";
    state(); std::cout<<"behavior OK\n"; voice(); std::cout<<"voice OK\n";
    auto base=executable_dir()/L"test-data"/std::to_wstring(random_nonzero());
    workspace(base/L"desk");std::cout<<"Workspace, profiles, UTC-free timers, bounded preview and microphone OK\n";
    database(base);
    {
        desktop::Store db(base/L"http");
        async_http(db);
    }
    std::cout<<"async WinHTTP loopback, timeout, cancellation and cap OK\n";
    std::cout<<"SQLite/DPAPI OK\n";
    tls(); std::cout<<"mutual TLS, short reads, pairing and untrusted pins OK\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<"\n";return 1;}
