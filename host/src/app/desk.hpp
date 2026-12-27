#pragma once
#include "desktop/store.hpp"
#include <ctime>
#include <deque>
#include <array>
#include <vector>
#include <filesystem>

namespace robot::desk {
constexpr UINT signal=WM_APP+84, refresh=WM_APP+85, announce=WM_APP+86, restrict_mode=WM_APP+87,folder=WM_APP+88;
constexpr UINT_PTR timer=936;
enum Trigger : unsigned { Working, Done, Failed, Waiting, File, Print, Message, Return,
                         Away, Break, Busy, Appointment, Focus, Night, Count };
inline constexpr const wchar_t* names[]={L"start",L"done",L"failed",L"waiting",L"file",L"print",L"message",
    L"return",L"away",L"break",L"busy",L"calendar",L"focus",L"night"};
struct Cue { std::string text; int face{}; bool speak{}; Millis expires{}; };
struct Question {std::string prompt,jpeg; unsigned epoch{};};
struct Sample {Usage process{};unsigned level{};};
class Hub {
    std::recursive_mutex mu_;
    HWND window_{};
    desktop::Store* store_{};
    struct Rule {std::string text; int effect{},face{};};
    struct Config {
        std::array<Rule,Count> rules{};
        int personality{},rest{},quiet{-1};
        bool restore{},bridge{},voice{},memory{},presence{},multi{},cpu{},calendar{},discover{},present{};
        std::string app,network;
    } cfg_;
    unsigned epoch_{1},mode_{99},rev_{1};
    int scope_{};
    bool paused_{},privacy_{},online_{},low_{},playing_{},sound_{},seen_{},cloud_wait_{};
    bool cpu_hot_{},office_requested_{},service_{},found_{};
    int panel_{-1};
    Millis pattern_end_{};
    std::string firmware_;
    unsigned disconnects_{},low_events_{},min_mv_{},max_mv_{};
    unsigned flags_{},mv_{},frame_id_{},mic_level_{},missed_{};
    int pan_{},tilt_{},system_cpu_{-1},last_minute_{-1};
    Millis sample_at_{},last_seen_{},away_at_{},next_rest_{},focus_end_{},hot_since_{},next_net_{},since_{};
    Millis preview_until_{},mic_until_{},last_capture_{},last_voice_{},last_ping_{};
    std::array<Millis,Count> emitted_{};
    std::deque<std::pair<Millis,std::string>> events_;
    std::deque<Cue> queue_;
    std::optional<Question> job_;
    std::string reply_,check_,last_event_;
    wire::Bytes frame_,pcm_;
    Sample perf_;
    struct Watch { HANDLE handle; DWORD pid; std::string label; uint64_t born{}; };
    struct Task { std::string id; int percent; Millis start; };
    std::vector<Task> tracked_;
    void checkpoint();
    void recover();
    std::vector<Watch> watched_;
    HANDLE directory_{};
    std::filesystem::path folder_path_;
    struct Pending { std::filesystem::path path; ULONGLONG size{},stamp{}; bool seen{}; };
    std::vector<Pending> pending_;
    OVERLAPPED notice_{};
    alignas(DWORD) std::array<unsigned char,2048> changes_{};
    void end_watch();
    void end_folder();
    bool subscribe();
    wire::Bytes candidate_;
    int progress_{-1};
    uint64_t idle_{},total_{};
    void clear_media();
    void record(std::string text);
    void emit(Trigger id,Millis now,const std::string& label={});
    void save(std::string_view key,const std::string& s);
    std::string get(std::string_view key);
    void config(std::string_view raw,bool persist);
    std::string options();
public:
    ~Hub();
    void choose_folder(HWND w,unsigned stamp);
    void watch_folder(const std::filesystem::path& path,unsigned stamp);
    bool wants_shell();
    void init(HWND w,desktop::Store& db,bool locked);
    void profile(const desktop::Settings& p);
    void pause(bool value);
    void close_web();
    void protect(bool privacy);
    void report(unsigned flags,unsigned mv,int pan,int tilt);
    void offline();
    void sample(Usage u,unsigned level);
    void activity(bool owner);
    std::wstring tray_summary();
    bool task(std::string_view message);
    void event(unsigned id);
    void shell(HWND w);
    void schedule();
    bool timer_needed();
    std::wstring toast();
    bool voice(std::wstring_view phrase);
    bool remember();
    bool allows_capture();
    void choose(HWND w);
    bool can_upgrade();
    wire::Bytes candidate();
    void progress(int value);
    void service(bool ready);
    void info(wire::View data);
    bool discover();
    int pattern();
    void jpeg(wire::View data);
    void pcm(wire::View data);
    bool meter();
    std::optional<Cue> pop();
    std::optional<Question> take();
    bool valid(unsigned epoch);
    void answer(unsigned epoch,std::string s);
    void appointment(std::time_t when);
    std::string web(std::string_view data,bool editing,int& status);
};
bool codex_done(std::wstring_view payload);
Hub& hub();
}
