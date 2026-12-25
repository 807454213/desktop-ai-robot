#include "sim_peer.hpp"
namespace {
std::optional<vision::Embedding> reference(const fs::path& package,const Bytes& jpeg) {
    vision::Runtime runtime;
    vision::Engine model(runtime,package/L"models");
    for(int i=0;i<2;++i) (void)model.run(jpeg,1000+i*200,true,{},true);
    return model.run(jpeg,1400,true,{},true).enrolled;
}
void offline(const fs::path& pkg) {
    Process host(pkg);
    Sleep(1000);
    Process copy(pkg,true);copy.wait_exit(10);
    host.check_modules();
    Report r(host,"offline");
    for(int i=0;i<15;++i) {Sleep(200);r.sample();}
    r.finish();
    host.menu(ID_EXIT);host.wait_exit();
}
void configure(desktop::Store& store,uint16_t port,const Fingerprint& pin,const vision::Embedding& owner) {
    store.seal(0,"peer",pin);
    store.save_owner(1,owner);
    for(Mode m:{Mode::Office,Mode::Home}) {
        auto c=store.settings(m);
        c.tts=m==Mode::Home;
        c.port=port;c.ip="127.0.0.1";
        store.save(c);
    }
}
void check_delay(std::string_view log,std::string_view a,std::string_view b,Millis target) {
    auto i=log.rfind(a),j=log.find(b,i);
    CHECK(i!=log.npos && j!=log.npos);
    auto timestamp=[&](size_t pos){return std::stoull(std::string(log.substr(log.rfind('\n',pos)+1,20)));};
    auto delta=timestamp(j)-timestamp(i);
    std::cout<<b<<" after "<<delta<<" ms\n";
    CHECK(delta+150>=target && delta<target+1200);
}
void desktop_suspend(const Process& host,UINT msg,UINT lock,UINT unlock) {
    host.post(msg,lock);Sleep(500);host.post(msg,unlock);
}
void control_checks(Device& d,Process& host,const Bytes& q) {
    auto before=d.stops,track_count=d.tracks;
    d.event(Event::PrivacyOn);
    d.until([&]{return !d.fps && d.stops>before;},1500,"privacy STOP");
    d.pictures(q,430,100);CHECK(!d.moving() && d.tracks==track_count);
    d.event(Event::PrivacyOff);
    d.until([&]{return d.fps>0;},1500,"privacy off");
    host.menu(ID_OFFICE);
    d.until([&]{return d.mode==Mode::Office && d.fps==1 && !(d.flags&3);},2000,"office mute");
    host.menu(ID_MEETING);
    d.until([&]{return d.mode==Mode::Meeting && !d.fps && !d.flags;},2000,"meeting");
    host.menu(ID_HOME);
    d.until([&]{return d.mode==Mode::Home && d.fps>0;},2000,"home");
    d.state(LowPower);
    d.until([&]{return !(d.flags&2);},2000,"low battery");
    d.state(0);
    d.until([&]{return d.flags&2;},2000,"normal battery");
    d.event(Event::Stop);
    d.until([&]{return !d.fps && !d.flags;},1500,"STOP event");
    d.event(Event::Home);
    d.until([&]{return d.fps>0;},1500,"local resume");
    std::cout<<"privacy, office/meeting/home, low battery and STOP OK\n";
}
void exercise(const fs::path& pkg,const fs::path& deps,const fs::path& dir,bool soak) {
    Listener listener;
    Identity server(Identity::Role::Device);
    auto q=sample_jpeg(deps,320,240),vga=sample_jpeg(deps,640,480),pcm=sample_pcm(deps);
    auto owner=reference(pkg,vga);CHECK(owner);
    Fingerprint host_pin;
    {
        desktop::Store db(dir);
        configure(db,listener.port,server.fingerprint(),*owner);
        Identity client(Identity::Role::Host,db.unseal(0,"identity"));
        host_pin=client.fingerprint();
    }
    Process host(pkg);
    std::set<uint32_t> seen;
    auto reconnect=[&] {
        auto d=std::make_unique<Device>(listener,server,host_pin);
        CHECK(seen.insert(d->generation()).second);
        std::cout<<"new TLS session "<<seen.size()<<"\n";
        return d;
    };
    auto d=reconnect();
    CHECK(d->mode==Mode::Home && d->fps==1);
    host.check_modules();
    host.menu(ID_OFFICE);
    d->until([&]{return d->mode==Mode::Office;},2000,"office");
    {
        d->pictures(q,1500,1010);
        Report idle(host,"office-1fps");
        d->metrics=&idle;
        d->pictures(q,soak?600000:4200,1010);
        idle.finish();d->metrics=nullptr;
        CHECK(!d->tracks && !d->identities && !d->statuses && d->fps==1);
    }
    host.menu(ID_HOME);
    d->until([&]{return d->mode==Mode::Home;},2000,"home");
    d->state(StatusPage);
    {
        Report track_metrics(host,"tracking+ID");
        d->metrics=&track_metrics;
        d->pictures(q,1700,215);
        d->pictures(vga,1000,220);
        d->until([&]{return d->identities && d->tracks;},3500,"SFace identity");
        CHECK(d->fps==5);
        host.check_modules();
        d->pictures(q,soak?297500:9600,soak?200:211);
        d->wait(420);
        track_metrics.finish();d->metrics=nullptr;
        std::cout<<"tracks="<<d->tracks<<" identities="<<d->identities<<" status="<<d->statuses<<"\n";
        CHECK(!d->moving() && d->tracks>10 && d->statuses>=2 && d->identities>=(soak?10u:1u));
    }
    d->state(0);
    d->wait(500);
    check_delay(log_text(dir),"sface.load","sface.unload",10000);
    {
        Report asr(host,"push-to-talk");
        d->metrics=&asr;
        for(int i=0;i<(soak?10:1);++i) d->voice(pcm);
        asr.finish();d->metrics=nullptr;
        host.check_modules(true); // Only an explicit local utterance loads sherpa.
        CHECK(count_in(log_text(dir),"asr.nonempty")== (soak?10:1));
    }
    {
        Report hold(host,"speech-idle"); d->metrics=&hold;
        d->wait(29000);hold.finish();d->metrics=nullptr;
        d->wait(1900);
    }
    auto log=log_text(dir);
    check_delay(log,"asr.nonempty","zipformer.unload",30000);
    host.check_modules(false); // Both the model and optional library were released.
    CHECK(log.find("研究感兴趣")==log.npos && log.find("controller.error")==log.npos);
    control_checks(*d,host,q);
    host.menu(ID_SPEAKER);d->wait(400);
    CHECK(!d->blocks); // no audio frames to legacy peers
    d->state(HasSpeaker); d->wait(120);
    d->stall_audio=true; host.menu(ID_SPEAKER);
    d->until([&]{return d->canceled && d->fps>0;},6000,"speaker credit timeout");
    CHECK(d->blocks==play_window && d->spoken==0);
    d->stall_audio=false;
    host.menu(ID_SPEAKER);
    d->until([&]{return d->spoken && d->fps>0 && (d->flags&4);},10000,"speaker EOF");
    CHECK(d->spoken==1 && d->voiced>4000 && d->blocks>50);
    std::cout<<"DeviceSim: no legacy audio, credit stall -> cancel, new SAPI phrase accepted, "
             <<d->blocks<<" frames incl. stall, ASR enabled again\n";
    auto first=d->generation();
    desktop_suspend(host,WM_WTSSESSION_CHANGE,WTS_SESSION_LOCK,WTS_SESSION_UNLOCK);
    d.reset();d=reconnect();
    d->stale(first);d->wait(360);CHECK(d->fps>0);
    desktop_suspend(host,WM_POWERBROADCAST,PBT_APMSUSPEND,PBT_APMRESUMEAUTOMATIC);
    d.reset();d=reconnect();
    d->silent_disconnect();d.reset();d=reconnect();
    CHECK(!d->moving() && !d->tracks);
    std::cout<<"WTS/power messages, generation rejection, 3 s heartbeat recovery OK\n";
    host.menu(ID_EXIT);host.wait_exit();
    log=log_text(dir);
    CHECK(log.find("locked")!=log.npos && log.find("suspended")!=log.npos && log.find("vision.error")==log.npos);
    CHECK(count_in(log,"host.start")==2 && count_in(log,"host.exit")==2);
    for(auto& item:fs::directory_iterator(dir))
        CHECK(item.path().filename()==L"memory.db" || item.path().extension()==L".log");
}
}
int wmain(int argc,wchar_t** argv) try {
    std::cout<<std::unitbuf;
    if(argc!=3 && argc!=4) {std::cerr<<"DeviceSim <RobotHost folder> <.deps folder> [--soak]\n";return 2;}
    SetConsoleOutputCP(CP_UTF8);
    ComInit com;Winsock ws;
    bool soak=argc==4 && std::wstring_view(argv[3])==L"--soak";
    auto pkg=fs::absolute(argv[1]),deps=fs::absolute(argv[2]);
    CHECK(fs::is_regular_file(pkg/L"RobotHost.exe"));
    auto root=executable_dir()/L"test-data"/(L"模拟-"+std::to_wstring(random_nonzero()));
    CHECK(fs::create_directories(root));
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA",root.c_str()));
    auto dir=root/L"RobotHost";
    std::cout<<"isolated data: "<<narrow(dir.native())<<"\n";
    offline(pkg);exercise(pkg,deps,dir,soak);
    std::cout<<"DeviceSim PASS\n";return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<"\n";return 1;}
