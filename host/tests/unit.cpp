#include <winsock2.h>
#include <sqlite3.h>
#include "support.hpp"
#include "audio/audio.hpp"
#include "behavior/state.hpp"
#include "desktop/store.hpp"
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
void state() {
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
int main() try {
    frames(); std::cout<<"frame OK\n"; calendar(); std::cout<<"ICS OK\n";
    state(); std::cout<<"behavior OK\n"; voice(); std::cout<<"voice OK\n";
    auto base=executable_dir()/L"test-data"/std::to_wstring(random_nonzero());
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
