#include "board/hardware.hpp"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_psram.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include <sys/time.h>

#if !defined(CONFIG_IDF_TARGET_ESP32S3) || !defined(CONFIG_SPIRAM_MODE_QUAD) || defined(CONFIG_FREERTOS_UNICORE)
#error The frozen board requires a dual-core ESP32-S3 with Quad PSRAM
#endif
#if !defined(CONFIG_ESP_CONSOLE_NONE) || !defined(CONFIG_ESP_CONSOLE_SECONDARY_NONE)
#error GPIO43 and USB are application signals, not log consoles
#endif
#if !defined(CONFIG_SCCB_HARDWARE_I2C_DRIVER_NEW) || !defined(CONFIG_SCCB_HARDWARE_I2C_PORT1)
#error OV2640 must use the new I2C driver on port 1
#endif
#if CONFIG_CAMERA_JPEG_MODE_FRAME_SIZE != 131072 || CONFIG_FREERTOS_HZ < 1000
#error Check the pinned JPEG allocation and scheduler tick in sdkconfig.defaults
#endif
namespace device::board {
namespace {
constexpr Calibration calibration{
    CONFIG_ROBOT_PATH_MOHM,CONFIG_ROBOT_START_MA,CONFIG_ROBOT_SETTLE_MS,
    CONFIG_ROBOT_PAN_CENTER,CONFIG_ROBOT_TILT_CENTER,
#ifdef CONFIG_ROBOT_PAN_SIGN
    -1,
#else
    1,
#endif
#ifdef CONFIG_ROBOT_TILT_SIGN
    -1
#else
    1
#endif
};
bool start(TaskFunction_t entry,const char* name,int stack,UBaseType_t priority,int core) {
    return xTaskCreatePinnedToCore(entry,name,stack,nullptr,priority,nullptr,core)==pdPASS;
}
}
Runtime rt(calibration,CONFIG_ROBOT_UTC_MINUTES);

void run() {
    safe_boot();
    auto& node=rt.node;
    UserPrefs persisted;
    bool storage=nvs_flash_init()==ESP_OK && init_identity(rt.identity,rt.trust,persisted);
    node.state.boot_reason(uint8_t(esp_reset_reason()));
    node.state.restore(persisted);
    node.state.allow_panel_test(CONFIG_ROBOT_BACKLIGHT_PERCENT>0);
    const auto wall=time(nullptr);
    if (wall>0) node.state.sync(uint64_t(wall),millis());
    auto* buffers=static_cast<uint8_t*>(heap_caps_malloc(2*jpeg_max,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if (buffers) rt.mail.attach({buffers,2*jpeg_max});
    const bool adc=init_adc();
    const bool drives=init_actuators();
    // Do not raise EN while other tasks are still being created.
    rt.lockout=true;
    bool safety=drives && start(actuate,"safety",4608,20,1);
    bool sampler=start(monitor,"run-adc",4096,18,0);
    bool display=start(panel,"st7789",5120,5,1);
    bool pdm=safety && start(microphone,"pdm",4608,8,1);
    bool camera=true;
#ifdef CONFIG_ROBOT_CAM_COMPATIBLE
    camera=safety && buffers && start(imaging,"ov2640",6144,6,1);
#endif
    bool communications_ok=storage && safety && start(communications,"links",14336,7,0);
    const bool base_ok=adc && sampler && safety && pdm && camera && display &&
        communications_ok && buffers && esp_psram_get_size()>=2*1024*1024;
    const auto* running=esp_ota_get_running_partition();
    esp_ota_img_states_t state{};
    bool pending=running && esp_ota_get_state_partition(running,&state)==ESP_OK && state==ESP_OTA_IMG_PENDING_VERIFY;
    bool authorized=false;
    for (;;) {
        UserPrefs next;
        Ms now;
        uint64_t utc;
        bool measured;
        {
            std::lock_guard guard(node.lock);
            next=node.state.preferences();
            now=millis();
            utc=node.state.utc(now);
            measured=!node.state.low();
        }
        if (!authorized && base_ok && rt.safety_up && node.screen_ok && measured && now>2000) {
            if (pending) {
                if (esp_ota_mark_app_valid_cancel_rollback()!=ESP_OK) esp_restart();
                pending=false;
            }
            authorized=true;
            rt.lockout=false;
        }
        if (pending && now>=15000) esp_ota_mark_app_invalid_rollback_and_reboot();
        if (storage && next!=persisted && persist_prefs(next)) persisted=next;
        if (utc) {
            const int64_t skew=int64_t(utc)-time(nullptr);
            if (skew>1 || skew< -1) {
                timeval t{time_t(utc),0};
                settimeofday(&t,nullptr);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
}
extern "C" void app_main() { device::board::run(); }
