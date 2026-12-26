#include "core/control.hpp"

namespace device {
Key Button::poll(bool pressed, Ms now) {
    if (raw_!=pressed) { raw_=pressed; since_=now; }
    if (raw_!=down_ && now-since_>=24) {
        down_=raw_;
        if (down_) { press_=now; held_=false; }
        else if (held_) { held_=false; return Key::Release; }
        else if (pending_ && now-released_<=350) { pending_=false; return Key::Double; }
        else { pending_=true; released_=now; }
    }
    if (down_ && !held_ && now-press_>=500) {
        const bool ask=pending_ && press_-released_<=350;
        pending_=false;
        held_=true;
        return ask?Key::Ask:Key::Hold;
    }
    if (!raw_ && !down_ && pending_ && now-released_>=350) { pending_=false; return Key::Single; }
    return Key::None;
}

void Control::restore(UserPrefs p) {
    user_.alarm=p.alarm<1440?p.alarm:0xffff;
    user_.muted=p.muted;
    user_.mode=p.mode<=Mode::Meeting?p.mode:Mode::Office;
}
void Control::push(Event e) {
    if (!live_) return;
    if (count_>=events_.size()) { offline(); return; }
    events_[(first_+count_++)%events_.size()]=e;
}
bool Control::pop(Event& e) {
    if (!count_) return false;
    e=events_[first_];
    first_=(first_+1)%events_.size();
    --count_;
    return true;
}

void Control::media_reset() {
    ++epoch_;
    motion_.stop();
    talking_=identified_=false;
    gaze_x_=gaze_y_=0;
    fps_=policy_=0;
    mood_=Mood::Quiet;
}
void Control::offline() {
    if (live_) retired_=live_;
    sound_.reset();
    alarm_pending_=false;
    owner_=Link::None;
    live_=0;
    count_=0;
    cpu_=ram_=-1;
    hint_until_=0;
    schedule_.fill(0);
    answer_.fill(0);
    media_reset();
}
void Control::lost(Link link, uint32_t gen) { if (current(link,gen)) offline(); }
bool Control::bind(Link link, uint32_t gen, Ms now) {
    if (pairing() || !reusable(gen) || link==Link::None ||
        (link==Link::Cdc && !usb_) || (owner_==Link::Cdc && link!=owner_)) return false;
    offline();
    owner_=link;
    live_=gen;
    last_rx_=now;
    if (user_.muted) push(Event::Stop);
    return true;
}
bool Control::begin_pair(unsigned code, Ms now) {
    if (!usb_ || pairing() || code>=1000000) return false;
    offline();
    pair_code_=int(code);
    pair_until_=now+60000;
    confirm_=allow_key_=code_shown_=false;
    return true;
}
void Control::cancel_pair() {
    pair_code_=-1;
    confirm_=allow_key_=false;
}
void Control::privacy_change(bool on) {
    if (on) sound_.abort(tick_at_);
    count_=0;
    media_reset();
    hint_until_=0;
    answer_.fill(0);
    schedule_.fill(0);
    push(on?Event::PrivacyOn:Event::PrivacyOff);
}
void Control::sensor_fault() {
    if (!privacy()) { fault_=true; privacy_change(true); }
}
void Control::end_voice() {
    if (!talking_) return;
    talking_=false;
    ++epoch_;
    push(Event::End);
}
void Control::key(Key event, Ms now) {
    if (pairing()) {
        if (!code_shown_) return;
        if (!allow_key_) allow_key_=button_.released();
        else if (event==Key::Single) confirm_=true;
        return;
    }
    if (event==Key::Single && now<ring_until_) { ring_until_=0; sound_.abort(now); return; }
    switch (event) {
    case Key::Single:
        if (sound_available_ && !privacy() && !low_ && !user_.muted &&
            user_.mode==Mode::Home && !talking_ && (!live_ || (policy_&1))) sound_.cue(now,false);
        status_=!status_;
        push(status_?Event::Status:Event::Home);
        break;
    case Key::Double:
        user_.muted=!user_.muted;
        if (user_.muted) {
            count_=0;
            sound_.abort(now); media_reset();
            push(Event::Stop);
        } else { status_=false; push(Event::Home); }
        break;
    case Key::Hold: case Key::Ask:
        if (live_ && !sound_.busy(now) && !privacy() && !low_ && !user_.muted && user_.mode!=Mode::Meeting && (policy_&4)) {
            motion_.stop();
            ++epoch_;
            talking_=true;
            talk_at_=now;
            push(event==Key::Ask?Event::Ask:Event::Talk);
        }
        break;
    case Key::Release: end_voice(); break;
    default: break;
    }
}

uint64_t Control::utc(Ms now) const {
    return time_base_ && now>=synced_at_ ? time_base_+(now-synced_at_)/1000 : 0;
}
uint64_t Control::local_minute(Ms now) const {
    const auto stamp=utc(now);
    return stamp?uint64_t(int64_t(stamp/60)+offset_):0;
}
void Control::sync(uint64_t stamp, Ms now) {
    if (stamp<1704067200ULL || stamp>=4102444800ULL) return; // 2024..2099
    // Apply a due alarm before a periodic TIME; never ring just because the PC changed time.
    clock_tick(now);
    time_base_=stamp;
    synced_at_=now;
    previous_minute_=local_minute(now);
}
void Control::clock_tick(Ms now) {
    if (timer_until_ && now>=timer_until_) { timer_until_=0; ring_until_=now+5000; }
    const auto m=local_minute(now);
    if (m && m==previous_minute_+1 && user_.alarm==m%1440 && m/1440!=alarm_day_) {
        ring_until_=now+5000;
        alarm_day_=m/1440;
    }
    previous_minute_=m;
}
bool Control::movable() const {
    return live_ && !privacy() && !low_ && !user_.muted && !talking_ && !sound_.busy(tick_at_) &&
           user_.mode==Mode::Home && (policy_&2) && fps_;
}
void Control::apply(View b, Ms now) {
    switch (Op(b[0])) {
    case Op::Stop: alarm_pending_=false; sound_.abort(now); stop_pending_=true; motion_.stop(); gaze_x_=gaze_y_=0; break;
    case Op::Policy: {
        const Mode mode=Mode(b[1]);
        const bool blocked=mode==Mode::Meeting || privacy() || user_.muted;
        const uint8_t flags=blocked?0:b[3];
        const uint8_t fps=blocked?0:b[2];
        const bool changed=mode!=user_.mode;
        if (changed || flags!=policy_ || fps!=fps_) ++epoch_;
        if (changed) {
            identified_=false;
            end_voice();
        }
        user_.mode=mode;
        policy_=flags;
        fps_=fps;
        if (mode!=Mode::Home || !(flags&1) || (sound_.speech() && (flags&4))) sound_.abort(now);
        if (!(policy_&4)) end_voice();
        if (!(policy_&8)) identified_=false;
        if (!movable()) motion_.stop();
        if (changed || blocked || (!fps && !flags)) {
            hint_until_=0;
            schedule_.fill(0);
            answer_.fill(0);
        }
        break;
    }
    case Op::Track:
        if (!stop_pending_ && movable()) {
            gaze_x_=int16_t(u16(&b[1]));
            gaze_y_=int16_t(u16(&b[3]));
            motion_.track(live_,gaze_x_,gaze_y_,now);
        }
        break;
    case Op::Status: cpu_=b[1]; ram_=b[2]; break;
    case Op::Timer: timer_until_=now+Ms(u32(&b[1]))*1000; break;
    case Op::Alarm: user_.alarm=uint16_t(u32(&b[1])); break;
    case Op::Identity: identified_=(policy_&8) && b[1]; break;
    case Op::Emotion: mood_=Mood(b[1]); break;
    case Op::Text: case Op::Schedule: {
        if (privacy() || user_.mode==Mode::Meeting) break;
        const bool text=Op(b[0])==Op::Text;
        auto& dst=text?answer_:schedule_;
        dst.fill(0);
        std::memcpy(dst.data(),b.data()+1,b.size()-1);
        if (text) { text_at_=now; hint_until_=dst[0]?now+8000:0; }
        break;
    }
    }
}
bool Control::handle(const Frame& f, Ms now) {
    if (!live_ || f.gen!=live_ || now-last_rx_>=heartbeat_ms) return false;
    if (f.type==Type::Play) {
        const bool allowed=sound_available_ && now>=ring_until_ && user_.mode==Mode::Home && !privacy() && !low_ &&
            !user_.muted && !pairing() && !talking_ && (policy_&1) && !(policy_&4);
        const bool was=sound_.active();
        if (!sound_.receive(f.data,now,allowed)) return false;
        if (!was && sound_.active()) { motion_.stop(); ++epoch_; }
    } else if (f.type==Type::Set) {
        if (!valid_command(f.data)) return false;
        apply(f.data,now);
    } else if (f.type==Type::Time && f.data.size()==8) {
        sync(u32(f.data.data()) | uint64_t(u32(f.data.data()+4))<<32,now);
    } else return false;
    last_rx_=now;
    return true;
}
Output Control::tick(Input in) {
    const Ms now=tick_at_=in.now;
    if (usb_ && !in.usb) motion_.source_removed();
    usb_=in.usb;
    if (pairing() && (!usb_ || now>=pair_until_)) cancel_pair();
    if (live_ && ((owner_==Link::Cdc && !usb_) || now-last_rx_>=heartbeat_ms)) offline();
    const bool was_private=privacy();
    if (in.privacy) { physical_=true; opening_=false; fault_=false; }
    else if (physical_) {
        if (!opening_) { opening_=true; open_at_=now; }
        else if (now-open_at_>=250) { physical_=false; opening_=false; }
    }
    if (privacy()!=was_private) privacy_change(privacy());
    motion_.sample(in.run_mv,now);
    const bool unsafe=!motion_.safe(now);
    if (unsafe && !low_) { ++epoch_; end_voice(); }
    low_=unsafe;
    if (in.run_mv>0 && in.run_mv<=3400) {
        if (!droop_) { droop_=true; low_at_=now; }
        else if (now-low_at_>=5000) suspended_=true;
    } else droop_=false;
    if (suspended_) { offline(); cancel_pair(); return {{},false,true}; }
    key(button_.poll(in.pressed,now),now);
    if (talking_ && now-talk_at_>=14500) end_voice();
    if (!movable() || stop_pending_) motion_.stop();
    stop_pending_=false;
    clock_tick(now);
    const bool quiet=low_ || privacy() || user_.muted || user_.mode!=Mode::Home || pairing();
    if (quiet) sound_.abort(now);
    const bool alarm=now<ring_until_ && !quiet && sound_available_ && (!live_ || (policy_&1));
    const bool chime=alarm && (ring_until_-now)%1000<200;
    if (!alarm) alarm_pending_=false;
    if (chime && !cue_edge_) {
        // Preserve the first alarm pulse across the 150 ms shutdown tail of a phrase.
        // A change of policy, explicit stop or dismissal must also clear the pending cue.
        end_voice();
        if (sound_.speech()) sound_.abort(now);
        alarm_pending_=true;
    }
    cue_edge_=chime;
    sound_.tick(now);
    if (alarm_pending_ && !sound_.busy(now)) {
        alarm_pending_=false;
        sound_.cue(now,true);
    }
    if (sound_.busy(now)) motion_.stop();
    return {motion_.tick(live_,now),chime,false};
}
Snapshot Control::snapshot() const {
    const unsigned mv=unsigned(std::clamp(motion_.voltage(),0,65535));
    const auto bits=uint8_t(Running | (sound_available_?HasSpeaker:0) | (sound_.busy(tick_at_)?SoundBusy:0) | (privacy()?Privacy:0) | (usb_?UsbValid:0) |
                             (low_?LowPower:0) | (status_?StatusPage:0));
    // Byte 1 is deliberately unknown. RUN is neither cell voltage nor a state of charge.
    Snapshot s{{bits,0xff,uint8_t(mv),uint8_t(mv>>8)}};
    put16(s.bytes.data()+4,uint16_t(motion_.pan()));
    put16(s.bytes.data()+6,uint16_t(motion_.tilt()));
    return s;
}
Media Control::media() const {
    if (!live_ || low_ || privacy() || user_.muted || user_.mode==Mode::Meeting) return {0,epoch_};
    const bool blocked=sound_.busy(tick_at_);
    return {live_,epoch_,uint8_t(talking_ || blocked?0:fps_),!blocked && talking_ && bool(policy_&4),bool(policy_&8)};
}
Screen Control::screen(Ms now) const {
    Screen s{};
    s.link=owner_;
    s.mode=user_.mode;
    s.mood=talking_?Mood::Listening:mood_;
    s.privacy=privacy(); s.low=low_; s.unknown_adc=motion_.voltage()<=0;
    s.muted=user_.muted || user_.mode!=Mode::Home;
    s.status=status_;
    s.talking=talking_;
    s.identified=identified_;
    s.notice=now<ring_until_;
    s.code=pair_code_;
    s.mv=motion_.voltage();
    s.cpu=cpu_; s.ram=ram_;
    s.gaze_x=gaze_x_; s.gaze_y=gaze_y_;
    s.ip=ip_;
    if (utc(now)) s.minutes=int(local_minute(now)%1440);
    if (timer_until_>now) s.seconds_left=int((timer_until_-now+999)/1000);
    if (!privacy() && user_.mode!=Mode::Meeting) {
        if (now<hint_until_) { s.text=answer_; s.text_age=now-text_at_; }
        else if (status_) s.text=schedule_;
    }
    return s;
}
}
