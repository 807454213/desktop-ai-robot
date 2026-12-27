#include "app/controller.hpp"
#include "app/desk.hpp"
#include "../../../shared/update.hpp"
#include "audio/playback.hpp"
#include "audio/cloud.hpp"
#include "protocol/link.hpp"
#include "desktop/desktop.hpp"
#include "desktop/http.hpp"
#include <algorithm>
#include <chrono>
#include <utility>

namespace robot {
namespace {
using namespace wire;
using namespace desktop;
using K=Stream::Kind;
// A full lease starts on receipt by the device. Stale inferences should
// not extend tracking by another lease after the subject disappears.
constexpr bool fresh_target(Millis received,Millis now) {
    return now>=received && now-received<lease_ms/3;
}
static_assert(fresh_target(50,149) && !fresh_target(50,150) && !fresh_target(50,49));
Identity load_identity(Store& store) {
    // The private key is scoped to this Windows account. A corrupt vault never
    // silently regenerates an identity against an existing device binding.
    auto key=store.unseal(0,"identity");
    if(key.empty()) {
        if(store.has(0,"peer")) throw Error("missing paired host identity");
        Identity created(Identity::Role::Host);
        key=created.private_key();
        store.seal(0,"identity",key);
    }
    struct WipeKey { Bytes& k; ~WipeKey(){SecureZeroMemory(k.data(),k.size());} } clear{key};
    return Identity(Identity::Role::Host,key);
}
class Engine final:public Observer {
    HWND hwnd_;
    Store& store_;
    Settings prefs_;
    Behavior behavior_;
    Target current_pose_{};
    Identity id_;
    Link link_;
    Inference infer_;
    Monitor monitor_;
    ProcessUsage process_;
    Http cloud_,weather_,visual_;
    std::vector<std::pair<std::string,std::string>> turns_;
    std::string question_;
    Millis last_turn_{},cue_end_{};
    Emotion cue_face_{};
    unsigned visual_epoch_{};
    bool usb_service_{},after_upgrade_{};
    Bytes upload_;
    uint32_t cursor_{},expected_{};
    uint8_t operation_{};
    Millis ack_by_{};
    void upload_tick(Millis now){
        if(upload_.empty()){
            upload_=desk::hub().candidate();
            if(upload_.empty())return;
            if(!usb_service_||low_||behavior_.blocked()||speaking_||behavior_.listening()){
                upload_.clear();desk::hub().progress(-1);return;
            }
            halt();cursor_=expected_=0;operation_=0;
        }
        if(low_||behavior_.blocked()||!usb_service_||(operation_&&now>=ack_by_))throw Error("upgrade interrupted");
        if(operation_)return;
        auto length=std::min<size_t>(upload_.size()-cursor_,upgrade::chunk);
        operation_=!cursor_?upgrade::start:length?upgrade::data:upgrade::commit;
        Bytes block(5+length);
        upgrade::tag(block.data(),operation_,cursor_?cursor_:uint32_t(upload_.size()));
        std::copy_n(upload_.begin()+cursor_,length,block.begin()+5);
        expected_=cursor_+uint32_t(length);ack_by_=now+5000;
        link_.send(Type::Update,std::move(block));
    }
    Millis query_at_{};
    bool meter_only_{};
    void forget(){for(auto& [q,a]:turns_){wipe(q);wipe(a);}turns_.clear();wipe(question_);last_turn_=0;}
    SpeechService speech_;
    audio::cloud::Capture capture_;
    audio::Playback playback_;
    bool can_play_{}, remote_busy_{}, low_{}, demo_{}, local_asr_{};
    std::vector<Appointment> calendar_;
    std::optional<vision::Embedding> owner_;
    std::optional<Policy> sent_;
    std::optional<Emotion> emotion_;
    std::string current_weather_,prior_appointment_;
    bool status_{},ask_{},ending_{},sampled_{},speaking_{},weather_shown_{};
    Millis enroll_until_{},audio_until_{},upload_after_{},next_frame_{},next_sample_{},next_weather_{},
           next_calendar_{},next_time_{},next_retry_{};
    void notify(Notice what,unsigned extra=0) {
        PostMessageW(hwnd_,wm_notice,WPARAM(what),LPARAM(extra));
    }
    void cancel_input() {
        meter_only_=false;
        infer_.reset(); capture_.clear();
        if(!speech_.synthesizing()) speech_.cancel();
        behavior_.end_voice(); audio_until_=upload_after_=0;ask_=ending_=false;
    }
    void voice_error(VoiceStatus status) {
        store_.log("speech.failed."+std::to_string(unsigned(status)));
        notify(Notice::CloudSpeech,unsigned(status));
    }
    void playback_state() {
        speaking_=playback_.active() || remote_busy_ || speech_.synthesizing();
        if(speaking_ && behavior_.listening()) cancel_input();
        behavior_.speaking(speaking_);
    }
    void finish_playback(bool done) {
        if(!done && demo_) notify(Notice::SpeakerUnavailable);
        if(speech_.synthesizing()) speech_.cancel();
        demo_=false; playback_.cancel(); playback_state();
        store_.log(done?"speaker.done":"speaker.failed");
    }
    void pump(Millis now) {
        // Catch up after a delayed wake, still bounded by acknowledged ring credits.
        for(unsigned i=0;playback_.active() && i<wire::play_window;++i) {
            std::optional<Bytes> packet;
            try { packet=playback_.next(now); }
            catch(const Error&) {
                auto stop=playback_.abort_packet();
                finish_playback(false);
                if(!stop.empty()) link_.send(Type::Play,std::move(stop));
                return;
            }
            if(!packet) return;
            link_.send(Type::Play,std::move(*packet));
        }
    }
    void cancel_media() {
        cancel_input(); speech_.cancel();
        playback_.cancel(); demo_=false; playback_state();
        cloud_.cancel();visual_.cancel();forget();cue_end_=0;
        desk::hub().close_web();
        if(weather_.active()) next_weather_=0;
        weather_.cancel(); weather_shown_=false;
        if(enroll_until_) notify(Notice::EnrollFailed);
        enroll_until_=0; next_frame_=next_retry_=0;
        sent_.reset(); emotion_.reset();
    }
    void halt() {
        link_.stop(); cancel_media();
    }
    void state(View info) {
        if(info.size()==8) current_pose_={int16_t(le16(info,4)),int16_t(le16(info,6))};
        desk::hub().report(info[0],le16(info,2),current_pose_.pan,current_pose_.tilt);
        bool was=behavior_.private_mode();
        bool privacy=(info[0]&Privacy)!=0;
        low_=(info[0]&LowPower)!=0;
        can_play_=(info[0]&HasSpeaker)!=0;
        remote_busy_=(info[0]&SoundBusy)!=0;
        status_=(info[0]&StatusPage)!=0;
        if(!status_) {monitor_.poll(false,0);weather_shown_=false;}
        if(was!=privacy) {
            behavior_.privacy(privacy);
            if(privacy) {halt();notify(Notice::Privacy);store_.log("privacy.on");}
            else {notify(link_notice_);store_.log("privacy.off");}
        }
        bool moving=behavior_.policy(now_ms()).motion;
        behavior_.low_power(low_);
        if(low_ && behavior_.listening()) cancel_input();
        if(speech_.synthesizing() && remote_busy_) finish_playback(false);
        if((playback_.active() || speech_.synthesizing()) && (low_ || !can_play_)) {
            link_.stop(); finish_playback(false);
        }
        playback_state();
        if(moving && !remote_busy_ && !behavior_.policy(now_ms()).motion) link_.stop();
    }
    void talk(bool ask) {
        auto now=now_ms();
        if(desk::hub().meter()){
            if(!low_&&behavior_.listen(now)){
                link_.stop();meter_only_=true;ending_=ask_=false;audio_until_=now+5000;
            }
            return;
        }
        if(ask && !prefs_.cloud.enabled) {
            reply("当前场景未开启云端问答",false);
            return;
        }
        if(low_ || !behavior_.listen(now)) return;
        cloud_.cancel(); link_.stop(); ask_=ask; ending_=false;
        audio_until_=now+15000;
        if(prefs_.speech.recognize) {
            // Evict pending visual work and any previously loaded local speech model.
            infer_.reset(); capture_.clear();
        } else if(local_asr_) {
            infer_.begin(now);
        } else {
            cancel_input();
            voice_error(VoiceStatus::Disabled);
            reply("请在电脑设置中启用云识别",false);
        }
    }
    void finish_talk(Millis now,bool released) {
        if(!behavior_.listening() || ending_) return;
        if(meter_only_){cancel_input();return;}
        ending_=true; audio_until_=0;
        if(!prefs_.speech.recognize) {infer_.end(now);return;}
        // A missing End, disconnected link or incomplete capture is not consent to upload.
        if(!released || low_ || behavior_.blocked() || !capture_.audible()) {
            cancel_input(); reply(released?"没有听清，请再试一次":"录音中断，请重试",false);
            return;
        }
        // Firmware also signals End when a local alarm or power fault takes over.
        // First drain the accompanying state/STOP notifications and the UI queue.
        upload_after_=now+80;
    }
    void dispatch_capture(Millis now) {
        if(!upload_after_ || now<upload_after_) return;
        upload_after_=0;
        if(!ending_ || !behavior_.listening() || low_ || remote_busy_ || behavior_.blocked() || !link_.online()) {
            cancel_input();return;
        }
        auto code=speech_.recognize(store_,prefs_,capture_.samples());
        capture_.clear();
        if(code!=VoiceStatus::Ok) {
            cancel_input();voice_error(code);
            reply(code==VoiceStatus::Limit?"云语音本月次数已用完":"云端识别不可用",false);
        }
    }
    void device_event(Event event) {
        switch(event) {
        case Event::PrivacyOn:
            desk::hub().protect(true);behavior_.privacy(true); halt(); notify(Notice::Privacy);store_.log("privacy.on");break;
        case Event::PrivacyOff:
            desk::hub().protect(false);behavior_.privacy(false);notify(link_notice_);store_.log("privacy.off");break;
        case Event::Stop:
            behavior_.stop();halt();store_.log("stop");break;
        case Event::Home: behavior_.resume(); status_=false;monitor_.poll(false,0);break;
        case Event::Status: status_=true;break;
        case Event::Talk: case Event::Ask: talk(event==Event::Ask);break;
        case Event::End: {auto end=now_ms();finish_talk(end,end<audio_until_);break;}
        case Event::Confirm:break;
        }
    }
    bool reply(const std::string& answer,bool speak=true) {
        if(answer.empty() || behavior_.blocked() || !link_.online()) return false;
        link_.set(text(Op::Text,answer));
        auto now=now_ms();
        if(!speak || !prefs_.tts || !behavior_.policy(now).sound || behavior_.listening() ||
           !can_play_ || speaking_ || low_) return false;
        if(prefs_.speech.synthesize) {
            auto code=speech_.synthesize(store_,prefs_,answer);
            if(code!=VoiceStatus::Ok) {voice_error(code);return false;}
        } else if(!playback_.start(wide(answer),now)) return false;
        playback_state();
        return true;
    }
    void phrase(const std::string& phrase,bool allow_cloud) {
        auto cmd=audio::route(wide(phrase));
        using A=audio::Action;
        switch(cmd.action) {
        case A::Stop: behavior_.stop();halt();break;
        case A::Mute:
            halt();store_.set_mode(Mode::Office);reload();notify(Notice::Muted);break;
        case A::Status:
            status_=true;reply("正在读取电脑状态",false);break;
        case A::Timer:
            link_.set(number(Op::Timer,cmd.value));reply("倒计时已设置");break;
        case A::Alarm:
            link_.set(number(Op::Alarm,cmd.value));reply("闹钟已设置");break;
        case A::Calendar: reply(next_appointment(calendar_,std::time(nullptr)));break;
        case A::Unknown:
            if(allow_cloud && !phrase.empty()) {
                if(!desk::hub().remember() || now_ms()-last_turn_>120000)forget();
                if(!cloud_.ask(store_,prefs_,phrase,{},turns_)) reply("问答未发送，请检查配置和预算",false);
                else if(desk::hub().remember())question_=phrase;
                break;
            }
            if(!allow_cloud && desk::hub().voice(wide(phrase))){reply("已发送电脑指令",false);break;}
            reply(phrase.empty()?"没有听清，请再试一次":"本地支持闹钟、倒计时、状态、日程和静音",false);break;
        }
    }
    void speech_result(Millis now) {
        if(!speech_.active()) return;
        auto result=speech_.poll(now);
        if(!result) return;
        // All media state is serialized here. A closed link/profile change destroys
        // the exchange so a late HTTP callback cannot resume a previous turn.
        const auto live=store_.settings();
        if(behavior_.blocked() || low_ || !link_.online() || live.mode!=prefs_.mode ||
           live.speech!=prefs_.speech || live.tts!=prefs_.tts) {
            audio::cloud::clear(result->pcm);wipe(result->text);
            cancel_media();return;
        }
        if(result->synthesis) {
            if(!can_play_ || remote_busy_ || !behavior_.policy(now).sound || !prefs_.tts) {
                audio::cloud::clear(result->pcm);finish_playback(false);return;
            }
            if(result->status!=VoiceStatus::Ok || !playback_.start_pcm(std::move(result->pcm),now_ms())) {
                demo_=false;
                voice_error(result->status==VoiceStatus::Ok?VoiceStatus::BadResponse:result->status);
                finish_playback(false);return;
            }
            store_.log("speech.tts.ready");playback_state();return;
        }
        if(!behavior_.listening() || !ending_) {wipe(result->text);return;}
        behavior_.end_voice();ending_=false;
        const bool allow_cloud=std::exchange(ask_,false);
        if(result->status==VoiceStatus::Ok) {
            store_.log(result->text.empty()?"speech.asr.empty":"speech.asr.ready");
            phrase(result->text,allow_cloud);
        } else {
            voice_error(result->status);reply("云端识别失败，请重试",false);
        }
        wipe(result->text);
    }
    void results(Millis now) {
        auto ready=infer_.take();
        for(auto& r:ready) {
            if(behavior_.blocked() || !link_.online()) break;
            switch(r.kind) {
            case Prediction::Kind::Image: {
                if(behavior_.listening() || !r.image.found) break;
                if(r.image.enrolled && enroll_until_ && now<=enroll_until_) {
                    owner_=r.image.enrolled;
                    store_.save_owner(prefs_.scope(),*owner_); enroll_until_=0;
                    store_.log("owner.saved"); notify(Notice::Enrolled);
                } else if(r.image.similarity) {
                    // Provisional convenience match only. Never used as an authorization check.
                    link_.set({uint8_t(Op::Identity),uint8_t(*r.image.similarity>=.5f)});
                    desk::hub().activity(*r.image.similarity>=.5f);
                    store_.log("owner.compared");
                }
                if(now<r.at || now-r.at>=lease_ms) break;
                behavior_.seen(now);
                const auto issued=now_ms();
                if(fresh_target(r.at,issued)) {
                    if(auto p=behavior_.track(issued,r.image.cx,r.image.cy,r.pose)) link_.set(track(p->pan,p->tilt));
                }
                break;
            }
            case Prediction::Kind::Transcript: case Prediction::Kind::AudioFailure: {
                if(!behavior_.listening()) break;
                behavior_.end_voice(); audio_until_=0;ending_=false;
                bool ask=std::exchange(ask_,false);
                if(r.kind==Prediction::Kind::Transcript) phrase(r.text,ask);
                else {notify(Notice::ModelError);reply("语音模型暂不可用",false);}
                break;
            }
            case Prediction::Kind::ImageFailure:
                next_retry_=now+2000; notify(Notice::ModelError);break;
            }
        }
    }
    void tools(Millis now) {
        if(auto usage=monitor_.poll(status_,now)) {
            link_.set({uint8_t(Op::Status),usage->cpu,usage->memory});
            if(!sampled_) {store_.log("status.sample");sampled_=true;}
        }
        if(now>=next_time_) {
            link_.send(Type::Time,time_sync(std::time(nullptr))); next_time_=now+60000;
        }
        if(behavior_.blocked()) return;
        if(!status_) weather_shown_=false;
        if(status_ && !prefs_.weather_url.empty() && now>=next_weather_) {
            current_weather_.clear();
            weather_.weather(prefs_.weather_url);
            next_weather_=now+1800000;
        }
        if(auto c=weather_.poll(now);c && !c->empty()) {
            current_weather_=std::move(*c);
            weather_shown_=false;
        }
        if(status_ && !weather_shown_ && !current_weather_.empty()) {
            reply("当前气温 "+current_weather_,false);
            weather_shown_=true;
        }
        if(auto answer=cloud_.poll(now)){
            if(!answer->empty()&&!question_.empty()&&desk::hub().remember()){
                if(turns_.size()>=3)turns_.erase(turns_.begin());
                turns_.emplace_back(std::move(question_),*answer);last_turn_=now;
            }
            wipe(question_);
            reply(answer->empty()?"云端暂不可用，仍可使用本地指令":*answer,!answer->empty());
        }
        if(!speaking_&&!behavior_.listening()&&!cloud_.active()&&!low_&&now>=cue_end_){
            if(auto cue=desk::hub().pop()){
                cue_face_=Emotion(cue->face);cue_end_=now+3000;
                reply(cue->text,cue->speak);
            }
        }
        if(now>=next_calendar_) {
            next_calendar_=now+60000;
            std::string next;
            calendar_.clear();
            if(!prefs_.calendar.empty()) try {
                calendar_=read_calendar(prefs_.calendar);
                next=next_appointment(calendar_,std::time(nullptr));
                for(auto& ap:calendar_)if(!ap.all_day && ap.start>std::time(nullptr)){desk::hub().appointment(ap.start);break;}
            } catch(const std::exception&) {store_.log("calendar.unavailable");}
            if(next!=prior_appointment_) {
                // A single NUL also clears the display on pre-R2 firmware.
                link_.set(next.empty()?Bytes{uint8_t(Op::Schedule),0}:text(Op::Schedule,next));
                prior_appointment_=std::move(next);
            }
        }
    }
    void refresh_policy(Millis now) {
        auto p=behavior_.policy(now);
        if(!local_asr_ && !prefs_.speech.recognize && !desk::hub().meter()) p.audio=false; // No unused microphone traffic.
        if(ending_ && prefs_.speech.recognize) p.audio=false;
        if(sent_!=p) {
            if(!sent_ || (sent_->fps==0 && !sent_->audio && !sent_->motion && !sent_->sound)) {
                next_calendar_=0;prior_appointment_.clear();
            }
            if(sent_ && sent_->motion && !p.motion && !remote_busy_) link_.stop();
            if(!sent_ || sent_->fps!=p.fps) next_frame_=0;
            link_.set(p.bytes()); sent_=p;
        }
        auto emotion=(now<cue_end_&&!behavior_.blocked()&&!behavior_.listening())?cue_face_:behavior_.emotion(now);
        if(emotion_!=emotion) {link_.set({uint8_t(Op::Emotion),uint8_t(emotion)});emotion_=emotion;}
    }
    void resources(Millis now) {
        if(now<next_sample_) return;
        next_sample_=now+1000;
        SYSTEM_POWER_STATUS ps{};
        bool saver=GetSystemPowerStatus(&ps) && ps.SystemStatusFlag==1;
        auto before=behavior_.level();
        auto usage=process_.sample();
        behavior_.observe(now,usage,infer_.identifying(),saver);
        desk::hub().sample(usage,behavior_.level());
        if(!turns_.empty() && (now-last_turn_>120000||!desk::hub().remember()))forget();
        if(before!=behavior_.level()) {
            if(behavior_.level()==4) halt();
            if(behavior_.level()>before) notify(Notice::Degraded,behavior_.level());
            store_.log("resource.level."+std::to_string(behavior_.level()));
        }
    }
    Notice link_notice_=Notice::Offline;
public:
    Engine(HWND hwnd,Store& store,vision::Runtime& ort,bool locked):
        hwnd_(hwnd),store_(store),id_(load_identity(store)),link_(id_,*this),
        infer_(ort,executable_dir()/L"models",store) {
        behavior_.lock(locked);
        reload();
    }
    void reload() {
        auto next=store_.settings();
        bool changed=next.ip!=prefs_.ip || next.port!=prefs_.port || next.com!=prefs_.com;
        halt();
        auto same_weather=next.weather_url==prefs_.weather_url && next.scope()==prefs_.scope();
        prefs_=std::move(next);
        desk::hub().profile(prefs_);
        local_asr_=!prefs_.speech.recognize && audio::local_recognizer();
        behavior_.mode(prefs_.mode);
        if(!same_weather) {next_weather_=0;current_weather_.clear();}
        owner_=store_.owner(prefs_.scope());
        prior_appointment_.clear();calendar_.clear();next_calendar_=0;
        if(!changed && link_.online()) try {
            link_.set({uint8_t(Op::Schedule),0});
            link_.set({uint8_t(Op::Text),0});
        } catch(const Error&) {link_.close();}
        // After HELLO the device may already be active while CAPS is still in flight.
        // A same-endpoint mode reload must not tear down that authenticated probe.
        if(changed || !link_.busy()) link_.configure({prefs_.ip,prefs_.port,prefs_.com},store_.unseal(0,"peer"));
    }
    void opened(K kind,const Frame& caps) override {
        playback_.reset();
        current_pose_={};
        behavior_.connect((caps.data[0]&Privacy)!=0,(caps.data[0]&LowPower)!=0);
        state(caps.data); next_time_=next_calendar_=0;prior_appointment_.clear();
        usb_service_=kind==K::Cdc&&caps.data.size()==8&&caps.data[1]==0xfe;
        query_at_=0;desk::hub().service(usb_service_);
        link_notice_=kind==K::Tcp?Notice::Wifi:Notice::Usb;
        notify(behavior_.private_mode()?Notice::Privacy:link_notice_);
        store_.log(kind==K::Tcp?"link.tcp":"link.usb");
        sent_.reset();emotion_.reset();
    }
    void closed() override {
        can_play_=remote_busy_=low_=false;
        if(!upload_.empty()){Bytes{}.swap(upload_);desk::hub().progress(-1);}
        usb_service_=false;desk::hub().offline();
        behavior_.disconnect();cancel_media(); status_=sampled_=false;
        monitor_.poll(false,0);notify(Notice::Offline); store_.log("link.offline");
    }
    void challenge(unsigned code) override {notify(Notice::PairCode,code);}
    void pairing_finished(std::optional<Fingerprint> pin) override {
        if(pin) {store_.seal(0,"peer",*pin);notify(Notice::Paired);}
        else notify(Notice::PairFailed);
    }
    void frame(Frame&& f) override {
        auto now=now_ms();
        switch(f.type) {
        case Type::Playback: {
            auto result=playback_.progress(f.data,now);
            if(result==audio::Playback::Result::Done) finish_playback(true);
            if(result==audio::Playback::Result::Failed) finish_playback(false);
            break;
        }
        case Type::Update:{
            if(upload_.empty()||!operation_||operation_!=f.data[0]||upgrade::get(f.data)!=expected_)throw Error("unexpected upgrade ack");
            cursor_=expected_;
            if(operation_==upgrade::commit){
                Bytes{}.swap(upload_);
                desk::hub().progress(100);after_upgrade_=true;break;
            }
            desk::hub().progress(int(99ull*cursor_/upload_.size()));
            operation_=0;break;
        }
        case Type::Service:{
            if(!usb_service_||f.data.size()!=8)break;
            desk::hub().info(f.data);
            auto ip=le32(f.data,4);
            // Accept only the paired module's private station address over USB.
            if(desk::hub().discover() && ((ip>>24)==10 || (ip>>20)==0xac1 || (ip>>16)==0xc0a8)){
                auto address=std::to_string(ip>>24)+"."+std::to_string((ip>>16)&255)+"."+
                             std::to_string((ip>>8)&255)+"."+std::to_string(ip&255);
                if(address!=prefs_.ip){
                    auto live=store_.settings();
                    if(live.mode==prefs_.mode&&live.ip==prefs_.ip && live.com==prefs_.com){
                        live.ip=address;store_.save(live);prefs_.ip=address;link_.fallback(address);
                        store_.log("usb.station.learned");
                        notify(Notice::Discovered);
                    }
                }
            }
            break;
        }
        case Type::State:state(f.data);break;
        case Type::Set:if(f.data.front()==uint8_t(Op::Stop)) device_event(Event::Stop);break;
        case Type::Event:device_event(Event(f.data.front()));break;
        case Type::Jpeg: {
            auto p=behavior_.policy(now);
            // GetTickCount64 can quantize a 200 ms frame interval to 187 ms.
            // Keep a deadline based on cadence so jitter doesn't halve the rate.
            if(p.fps && now+20>=next_frame_ && now>=next_retry_) {
                const Millis period=1000/p.fps;
                next_frame_=(now>next_frame_+period ? now : next_frame_)+period;
                desk::hub().jpeg(f.data);
                infer_.image(now,std::move(f.data),p.identify,enroll_until_>now,owner_,current_pose_);
            }
            break;
        }
        case Type::Pcm:
            if(behavior_.listening() && !ending_ && now<audio_until_) {
                if(meter_only_){desk::hub().pcm(f.data);audio::cloud::clear(f.data);break;}
                bool ok=prefs_.speech.recognize ? capture_.append(f.data) : infer_.samples(now,std::move(f.data));
                if(!ok) {cancel_media();store_.log("pcm.overflow");reply("音频中断，请重试",false);}
            }
            audio::cloud::clear(f.data);
            break;
        default:break;
        }
    }
    void wifi_saved(bool ok) override {notify(ok?Notice::WifiSaved:Notice::WifiFailed);}
    void action(Action a,unsigned value,const provisioning::Profile* profile) {
        if(!upload_.empty())link_.close();
        switch(a) {
        case Action::Reload:reload();break;
        case Action::Lock:case Action::Suspend:
            desk::hub().pause(true);
            if(a==Action::Lock) behavior_.lock(true);else behavior_.sleep(true);
            link_.close();cancel_media();store_.log(a==Action::Lock?"locked":"suspended");break;
        case Action::Unlock:behavior_.lock(false);desk::hub().pause(!behavior_.may_connect());break;
        case Action::Wake:link_.close();behavior_.sleep(false);desk::hub().pause(!behavior_.may_connect());break;
        case Action::WifiSetup:
            try {
                if(!profile || !behavior_.may_connect() || !link_.provision(*profile)) wifi_saved(false);
            } catch(const Error&) {link_.close();wifi_saved(false);}
            break;
        case Action::Pair:
            if(!behavior_.may_connect() || !link_.pair(now_ms())) notify(Notice::PairFailed);
            break;
        case Action::Approve:link_.approve(value);break;
        case Action::CancelPair:link_.cancel_pair();break;
        case Action::Enroll:
            if(behavior_.blocked() || prefs_.mode!=Mode::Home || behavior_.level()!=0) notify(Notice::EnrollFailed);
            else enroll_until_=now_ms()+45000;
            break;
        case Action::TestSpeaker:
            try {
                if(!speaking_ && prefs_.tts && behavior_.policy(now_ms()).sound &&
                   !behavior_.listening() && can_play_ && !low_) {
                    demo_=reply("你好，我是你的桌面机器人。这是机身语音试播。");
                    if(!demo_ && !prefs_.speech.synthesize) notify(Notice::SpeakerUnavailable);
                } else notify(Notice::SpeakerUnavailable);
            } catch(const Error&) {link_.close();notify(Notice::SpeakerUnavailable);}
            break;
        case Action::Stop:behavior_.stop();halt();break;
        case Action::Quit:link_.close();cancel_media();break;
        }
    }
    int tick() {
        auto now=now_ms();
        resources(now);
        if(!behavior_.may_connect()) return 1000;
        try {
            link_.poll(now);
            if(std::exchange(after_upgrade_,false)){link_.close();return 500;}
            if(usb_service_)upload_tick(now);
            if(!upload_.empty())return 5;
            auto& desk=desk::hub();
            if(meter_only_&&!desk.meter())cancel_input();
            if(visual_.active()&&!desk.valid(visual_epoch_))visual_.cancel();
            if(!visual_.active())if(auto job=desk.take()){
                visual_epoch_=job->epoch;
                if(desk.valid(job->epoch) && (!visual_.ask(store_,prefs_,job->prompt,job->jpeg)))
                    desk.answer(job->epoch,"未发送，请检查问答授权、模型和预算。");
                wipe(job->jpeg);wipe(job->prompt);
            }
            if(auto answer=visual_.poll(now)){
                if(desk.valid(visual_epoch_)){
                    desk.answer(visual_epoch_,answer->empty()?"问答失败，请检查模型是否支持图片。":*answer);
                    if(!answer->empty()&&link_.online()&&!behavior_.blocked())reply(*answer,false);
                }
            }
            if(link_.online()) {
                now=now_ms();
                if(enroll_until_ && now>=enroll_until_) {notify(Notice::EnrollFailed);enroll_until_=0;}
                if(audio_until_ && now>=audio_until_) finish_talk(now,false);
                dispatch_capture(now);
                speech_result(now);
                // Install the new scene before publishing its first calendar or reply.
                if(!sent_) refresh_policy(now);
                if(usb_service_&&!behavior_.blocked()){
                    int pattern=desk.pattern();
                    if(pattern>0 || !query_at_ || (now>=query_at_&&desk.discover())){
                        link_.send(Type::Service,{uint8_t(pattern>0?pattern:0)});
                        query_at_=now+15000;
                    }
                }
                results(now);tools(now);refresh_policy(now);pump(now_ms());
            }
        } catch(const Error&) {link_.close();}
        return (behavior_.listening() || speech_.active() || playback_.active())?4:link_.busy()?10:400;
    }
};
}
Controller::Controller(HWND hwnd,Store& s,vision::Runtime& ort,bool locked)
    :hwnd_(hwnd),store_(s),ort_(ort),start_locked_(locked),thread_([this]{run();}){}
Controller::~Controller() {
    post(Action::Quit);
    thread_.join();
}
void Controller::post(Action a,unsigned value) {
    {std::scoped_lock lock(mutex_); commands_.push_back({a,value});}
    changed_.notify_one();
}
void Controller::provision(std::unique_ptr<provisioning::Profile> p) {
    {std::scoped_lock lock(mutex_); commands_.push_back({Action::WifiSetup,0,std::move(p)});}
    changed_.notify_one();
}
void Controller::run() noexcept {
    try {
        SetThreadDescription(GetCurrentThread(),L"RobotHost link");
        ComInit com; Winsock sockets;
        Engine engine(hwnd_,store_,ort_,start_locked_);
        bool idle=true;
        auto idle_mode=[&](bool requested) {
            if(requested!=idle){eco(requested);idle=requested;}
        };
        eco(true);
        for(;;) {
            std::deque<Entry> work;
            {std::scoped_lock lock(mutex_);work.swap(commands_);}
            if(!work.empty()) idle_mode(false);
            for(auto& entry:work) {
                engine.action(entry.action,entry.value,entry.profile.get());
                entry.profile.reset();
                if(entry.action==Action::Quit) return;
            }
            int wait=engine.tick();
            // Deadlines are short only for an active audio exchange. Leave the
            // rest of the session in EcoQoS and never boost above normal.
            idle_mode(wait!=4);
            std::unique_lock lock(mutex_);
            changed_.wait_for(lock,std::chrono::milliseconds(wait),[&]{return !commands_.empty();});
        }
    } catch(...) {
        store_.log("controller.error");
        PostMessageW(hwnd_,wm_notice,WPARAM(Notice::Failure),0);
    }
}
}
