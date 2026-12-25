#include "board/hardware.hpp"
#include "board/pins.hpp"
#include "driver/ledc.h"
#include "driver/gptimer.h"
#include "hal/ledc_ll.h"
#include "esp_adc/adc_continuous.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include <array>

namespace device::board {
namespace {
constexpr auto speed=LEDC_LOW_SPEED_MODE;
adc_continuous_handle_t adc{};
constexpr unsigned batch=8;
static_assert(sizeof(adc_digi_output_data_t)==4);
adc_cali_handle_t cal{};
bool pwm_ok{};
Drive last{};
gptimer_handle_t audio_clock{};
bool audio_on{};
bool amp_on{};

// Only channel 4 belongs to this callback. No driver locks, logging, allocation or TLS here.
bool IRAM_ATTR audio_sample(gptimer_handle_t, const gptimer_alarm_event_data_t*, void* arg) {
    auto v=static_cast<Playback*>(arg)->sample();
    ledc_ll_set_duty_int_part(&LEDC,speed,LEDC_CHANNEL_4,v);
    ledc_ll_set_duty_start(&LEDC,speed,LEDC_CHANNEL_4);
    ledc_ll_ls_channel_update(&LEDC,speed,LEDC_CHANNEL_4);
    return false;
}
// R83 must hold CTRL below its 0.2 V shutdown ceiling without relying on
// the GPIO's guaranteed VOL under load. Pull down first, then release both
// internal pulls and the driver. On enable, preload the latch before driving.
esp_err_t drive_amp(bool enable) {
    const auto ctrl=pin(pins::amp);
    const auto latch=gpio_set_level(ctrl,enable ? 1 : 0);
    if (enable && latch!=ESP_OK) return latch;
    const auto dir=gpio_set_direction(ctrl,enable ? GPIO_MODE_OUTPUT : GPIO_MODE_DISABLE);
    return dir==ESP_OK ? latch : dir;
}
void silence() {
    drive_amp(false);
    amp_on=false;
    if (audio_on) {
        gptimer_stop(audio_clock);
        ledc_stop(speed,LEDC_CHANNEL_4,0);
        audio_on=false;
    }
}

void low(int n) {
    ESP_ERROR_CHECK(gpio_set_level(pin(n),0));
    gpio_config_t p{};
    p.pin_bit_mask=1ULL<<n;
    p.mode=GPIO_MODE_OUTPUT;
    ESP_ERROR_CHECK(gpio_config(&p));
}
void cut() {
    if (pwm_ok) {
        ledc_stop(speed,LEDC_CHANNEL_0,0);
        ledc_stop(speed,LEDC_CHANNEL_1,0);
    }
    gpio_set_level(pin(pins::en),0);
    last={};
}
void shutdown() {
    cut();
    silence();
}
bool timer(ledc_timer_t id,ledc_timer_bit_t bits,uint32_t freq) {
    ledc_timer_config_t cfg{};
    cfg.speed_mode=speed;
    cfg.timer_num=id;
    cfg.duty_resolution=bits;
    cfg.freq_hz=freq;
    cfg.clk_cfg=LEDC_USE_APB_CLK;
    return ledc_timer_config(&cfg)==ESP_OK;
}
bool pwm(int gpio,ledc_timer_t timer_id,ledc_channel_t ch) {
    ledc_channel_config_t cfg{};
    cfg.gpio_num=gpio;
    cfg.speed_mode=speed;
    cfg.channel=ch;
    cfg.timer_sel=timer_id;
    return ledc_channel_config(&cfg)==ESP_OK && ledc_stop(speed,ch,0)==ESP_OK;
}
bool duty(ledc_channel_t ch,int value) {
    if (!value) return ledc_stop(speed,ch,0)==ESP_OK;
    return ledc_set_duty(speed,ch,uint32_t(value))==ESP_OK && ledc_update_duty(speed,ch)==ESP_OK;
}
bool init_sound() {
    if (!timer(LEDC_TIMER_3,LEDC_TIMER_8_BIT,312500) ||
        !pwm(pins::audio,LEDC_TIMER_3,LEDC_CHANNEL_4)) return false;
    gptimer_config_t cfg{};
    cfg.clk_src=GPTIMER_CLK_SRC_DEFAULT;
    cfg.direction=GPTIMER_COUNT_UP;
    cfg.resolution_hz=8000000;
    if (gptimer_new_timer(&cfg,&audio_clock)!=ESP_OK) return false;
    gptimer_event_callbacks_t cb{};
    cb.on_alarm=audio_sample;
    gptimer_alarm_config_t alarm{};
    alarm.alarm_count=500;
    alarm.flags.auto_reload_on_alarm=true;
    return gptimer_register_event_callbacks(audio_clock,&cb,&rt.node.state.sound())==ESP_OK &&
        gptimer_set_alarm_action(audio_clock,&alarm)==ESP_OK && gptimer_enable(audio_clock)==ESP_OK;
}
void update_sound(Control& state,bool blocked) {
    auto& p=state.sound();
    if (blocked) p.abort(millis());
    // Keep the existing clock at midpoint until CTRL has discharged. A cue
    // aborted before starting must not create a new PWM edge just for its tail.
    if (!p.busy(millis()) || (!audio_on && !p.needs_carrier())) {
        if (audio_on || amp_on) silence();
        p.outputs_applied(false,false,millis()+1);
        return;
    }
    if (!audio_on) {
        if (!audio_clock || !duty(LEDC_CHANNEL_4,Playback::silence) ||
            gptimer_set_raw_count(audio_clock,0)!=ESP_OK || gptimer_start(audio_clock)!=ESP_OK) {
            drive_amp(false);
            ledc_stop(speed,LEDC_CHANNEL_4,0);
            state.speaker_ready(false);
            return;
        }
        audio_on=true;
    }
    if (amp_on!=p.amp()) {
        if (drive_amp(p.amp())!=ESP_OK) {
            silence(); state.speaker_ready(false); rt.lockout=true;
            return;
        }
        amp_on=p.amp();
    }
    // Round up: an integer millisecond sample just before a boundary must
    // never shorten the analogue bias, warm-up or shutdown interval.
    p.outputs_applied(audio_on,amp_on,millis()+1);
}
bool pulse(ledc_channel_t ch,int us) {
    if (us!=0 && (us<1000 || us>2000)) return false;
    return duty(ch,(us*16384+10000)/20000);
}
bool write_drive(Drive next) {
    if (!next.enable) { if (last.enable) cut(); return true; }
    if (!last.enable) {
        // The first powered tick must always have both signal pins low.
        if (next.pan_us || next.tilt_us) return false;
        cut();
        if (gpio_set_level(pin(pins::en),1)!=ESP_OK) return false;
    }
    if (next.pan_us!=last.pan_us && !pulse(LEDC_CHANNEL_0,next.pan_us)) return false;
    if (next.tilt_us!=last.tilt_us && !pulse(LEDC_CHANNEL_1,next.tilt_us)) return false;
    last=next;
    return true;
}
int sample() {
    if (!adc || !cal) { vTaskDelay(pdMS_TO_TICKS(10)); return 0; }
    // Never wait indefinitely for a conversion. Eight samples at 1600 Hz = 5 ms.
    std::array<adc_digi_output_data_t,batch> samples{};
    uint32_t bytes{};
    const auto err=adc_continuous_read(adc,reinterpret_cast<uint8_t*>(samples.data()),
                                       sizeof(samples),&bytes,12);
    if (err!=ESP_OK || bytes!=sizeof(samples)) {
        if (err!=ESP_ERR_TIMEOUT) vTaskDelay(pdMS_TO_TICKS(5));
        return 0;
    }
    int lowest=4095;
    for (auto s:samples) {
        if (s.type2.unit!=ADC_UNIT_1 || s.type2.channel!=ADC_CHANNEL_0) return 0;
        lowest=std::min(lowest,int(s.type2.data));
    }
    int pin_mv=0;
    if (adc_cali_raw_to_voltage(cal,lowest,&pin_mv)!=ESP_OK) return 0;
    return pin_mv>0 && pin_mv<=2350 ? 2*pin_mv : 0;
}
void IRAM_ATTR trip(void* arg) {
    static_cast<EdgeLatch*>(arg)->raise();
    BaseType_t wake=pdFALSE;
    if (rt.motion_task) vTaskNotifyGiveFromISR(rt.motion_task,&wake);
    if (wake) portYIELD_FROM_ISR();
}
}
void floating(int n) {
    gpio_config_t p{};
    p.pin_bit_mask=1ULL<<n;
    p.mode=GPIO_MODE_INPUT;
    p.intr_type=GPIO_INTR_DISABLE;
    ESP_ERROR_CHECK(gpio_config(&p));
}
void safe_boot() {
    for (int n:{pins::en,pins::pan,pins::tilt,pins::bl,pins::amp,pins::audio}) low(n);
    ESP_ERROR_CHECK(drive_amp(false));
    for (int n:{pins::usb,pins::privacy,pins::key,40,pins::sda,pins::scl,pins::vsync,
                pins::href,pins::pclk,pins::pdm_clk,pins::pdm_data,pins::xclk}) floating(n);
    for (int n:pins::data) floating(n);
    ESP_ERROR_CHECK(esp_register_shutdown_handler(shutdown));
}
bool init_adc() {
    adc_cali_curve_fitting_config_t curve{};
    curve.unit_id=ADC_UNIT_1;
    curve.chan=ADC_CHANNEL_0;
    curve.atten=ADC_ATTEN_DB_12;
    curve.bitwidth=ADC_BITWIDTH_12;
    if (adc_cali_create_scheme_curve_fitting(&curve,&cal)!=ESP_OK) return false;
    adc_continuous_handle_cfg_t cfg{};
    cfg.conv_frame_size=batch*sizeof(adc_digi_output_data_t);
    cfg.max_store_buf_size=2*cfg.conv_frame_size;
    cfg.flags.flush_pool=true;
    if (adc_continuous_new_handle(&cfg,&adc)!=ESP_OK) return false;
    adc_digi_pattern_config_t channel{};
    channel.atten=ADC_ATTEN_DB_12;
    channel.channel=ADC_CHANNEL_0;
    channel.unit=ADC_UNIT_1;
    channel.bit_width=ADC_BITWIDTH_12;
    adc_continuous_config_t settings{};
    settings.pattern_num=1;
    settings.adc_pattern=&channel;
    settings.sample_freq_hz=1600;
    settings.conv_mode=ADC_CONV_SINGLE_UNIT_1;
    settings.format=ADC_DIGI_OUTPUT_FORMAT_TYPE2;
    if (adc_continuous_config(adc,&settings)==ESP_OK && adc_continuous_start(adc)==ESP_OK) return true;
    adc_continuous_deinit(adc);
    adc=nullptr;
    return false;
}
bool init_actuators() {
    pwm_ok=timer(LEDC_TIMER_1,LEDC_TIMER_14_BIT,50) &&
           pwm(pins::pan,LEDC_TIMER_1,LEDC_CHANNEL_0) && pwm(pins::tilt,LEDC_TIMER_1,LEDC_CHANNEL_1);
    rt.node.state.speaker_ready(init_sound());
    rt.node.state.sound().outputs_applied(false,false,millis()+1);
    cut();
    return pwm_ok;
}

void monitor(void*) {
    // Core 0. One atomic word carries a 16-bit timestamp and a calibrated RUN sample.
    for (;;) {
        const int mv=sample();
        rt.voltage.store((uint32_t(millis())<<16)|uint32_t(mv));
        if (mv<=3400) {
            rt.bad_sample.store(true);
            if (rt.safety_up.load()) xTaskNotifyGive(rt.motion_task);
        }
    }
}
void actuate(void*) {
    rt.motion_task=xTaskGetCurrentTaskHandle();
    auto& node=rt.node;
    ESP_ERROR_CHECK(gpio_install_isr_service(ESP_INTR_FLAG_IRAM));
    ESP_ERROR_CHECK(gpio_set_intr_type(pin(pins::privacy),GPIO_INTR_POSEDGE));
    ESP_ERROR_CHECK(gpio_set_intr_type(pin(pins::usb),GPIO_INTR_NEGEDGE));
    ESP_ERROR_CHECK(gpio_isr_handler_add(pin(pins::privacy),trip,&node.cover_trip));
    ESP_ERROR_CHECK(gpio_isr_handler_add(pin(pins::usb),trip,&node.usb_trip));
    for (;;) {
        Output out{};
        {
            std::lock_guard guard(node.lock);
            const auto reading=rt.voltage.load();
            const Ms now=millis();
            const auto age=uint16_t(uint32_t(now)-(reading>>16));
            const bool privacy=node.cover_trip.consume() || high(pins::privacy);
            const bool usb=!node.usb_trip.consume() && high(pins::usb);
            int mv=age<=25?int(reading&0xffff):0;
            if (rt.bad_sample.exchange(false) && mv>3400) mv=0;
            out=node.state.tick({now,mv,usb,privacy,!high(pins::key)});
            if (rt.lockout.load() || node.cover_trip.load() || high(pins::privacy)) {
                node.state.inhibit();
                out.drive={};
            }
            if (!write_drive(out.drive)) { cut(); rt.lockout=true; }
            update_sound(node.state, rt.lockout.load() || node.shutting_down.load() || node.cover_trip.load() ||
                         high(pins::privacy) || node.usb_trip.load() || out.sleep);
        }
        rt.safety_up=true;
        if (out.sleep) {
            shutdown();
            node.shutting_down=true;
            vTaskDelay(pdMS_TO_TICKS(300));
            esp_deep_sleep_start(); // RUN must be cycled to wake
        }
        ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(5));
    }
}
}
