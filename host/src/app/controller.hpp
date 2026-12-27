#pragma once
#include "app/inference.hpp"
#include <condition_variable>
#include "../../../shared/wifi_profile.hpp"

namespace robot {
inline constexpr UINT wm_notice=WM_APP+27;
enum class Notice : unsigned { Offline, Wifi, Usb, PairCode, Paired, PairFailed, Enrolled,
                               EnrollFailed, Privacy, Muted, Failure, Degraded, SpeakerUnavailable, CloudSpeech, ModelError, WifiSaved, WifiFailed, Discovered };
enum class Action : unsigned { Reload, Lock, Unlock, Suspend, Wake, Pair, Approve, CancelPair, Enroll, TestSpeaker, WifiSetup, Stop, Quit };

class Controller {
    struct Entry {Action action; unsigned value; std::unique_ptr<provisioning::Profile> profile{};};
    HWND hwnd_;
    desktop::Store& store_;
    vision::Runtime& ort_;
    bool start_locked_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Entry> commands_;
    std::thread thread_;
    void run() noexcept;
public:
    Controller(HWND,desktop::Store&,vision::Runtime&,bool locked);
    ~Controller();
    Controller(const Controller&)=delete;
    void post(Action action,unsigned value=0);
    void provision(std::unique_ptr<provisioning::Profile>);
};
}
