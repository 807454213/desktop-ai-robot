#pragma once
#include "core/node.hpp"
#include "core/secure.hpp"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"

namespace device::board {
constexpr gpio_num_t pin(int n) { return static_cast<gpio_num_t>(n); }
inline Ms millis() { return Ms(esp_timer_get_time()/1000); }
inline bool high(int n) { return gpio_get_level(pin(n))!=0; }
void floating(int n);
void safe_boot();
bool init_actuators();
bool init_adc();
void monitor(void*);
void actuate(void*);
void panel(void*);
void imaging(void*);
void microphone(void*);
void communications(void*);
bool init_identity(Identity& id,Trust& trust,UserPrefs& prefs);
bool persist_trust(const Trust& t);
bool persist_prefs(const UserPrefs& p);
struct AccessPoint {
    char ssid[33]{};
    char password[65]{};
};
bool save_wifi_profile(View data);
bool wifi_profile(int index,AccessPoint& result);
struct Runtime {
    Node node;
    Mailbox mail;
    Identity identity;
    Trust trust;
    TaskHandle_t motion_task{};
    std::atomic<uint32_t> voltage{};
    std::atomic<bool> safety_up{}, lockout{}, bad_sample{};
    explicit Runtime(Calibration c,int tz) : node(c,tz) {}
};
extern Runtime rt;
}
