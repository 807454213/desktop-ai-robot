#include "board/hardware.hpp"
#include "board/pins.hpp"
#include "driver/i2c_master.h"
#include "driver/i2s_pdm.h"
#include "driver/ledc.h"
#include "esp_camera.h"
#include "cam_hal.h"

namespace device::board {
namespace {
bool same(Media a,Media b) { return a.generation && a.generation==b.generation && a.epoch==b.epoch; }
bool covered() { return high(pins::privacy) || rt.node.cover_trip.load(); }
void fault() {
    std::lock_guard guard(rt.node.lock);
    rt.node.state.sensor_fault();
}
struct Camera {
    i2c_master_bus_handle_t bus{};
    bool ready{}, clock{};
    bool start() {
        if (covered()) return false;
        i2c_master_bus_config_t options{};
        options.i2c_port=I2C_NUM_1;
        options.sda_io_num=pin(pins::sda);
        options.scl_io_num=pin(pins::scl);
        options.clk_source=I2C_CLK_SRC_DEFAULT;
        options.glitch_ignore_cnt=7;
        options.flags.enable_internal_pullup=false;
        if (i2c_new_master_bus(&options,&bus)!=ESP_OK) return false;
        ledc_timer_config_t timer{};
        timer.speed_mode=LEDC_LOW_SPEED_MODE;
        timer.timer_num=LEDC_TIMER_0;
        timer.duty_resolution=LEDC_TIMER_1_BIT;
        timer.freq_hz=20000000;
        timer.clk_cfg=LEDC_USE_APB_CLK;
        ledc_channel_config_t ch{};
        ch.gpio_num=pins::xclk;
        ch.speed_mode=LEDC_LOW_SPEED_MODE;
        ch.channel=LEDC_CHANNEL_2;
        ch.timer_sel=LEDC_TIMER_0;
        ch.duty=1;
        if (covered() || ledc_timer_config(&timer)!=ESP_OK || ledc_channel_config(&ch)!=ESP_OK) return false;
        clock=true;
        camera_config_t cfg{};
        cfg.pin_pwdn=cfg.pin_reset=-1;
        // Leave XCLK routed to timer 0. The S3 camera HAL otherwise reroutes it to LCD_CAM.
        cfg.pin_xclk=-1;
        cfg.xclk_freq_hz=20000000;
        cfg.ledc_timer=LEDC_TIMER_0;
        cfg.ledc_channel=LEDC_CHANNEL_2;
        cfg.pin_sccb_sda=cfg.pin_sccb_scl=-1;
        cfg.sccb_i2c_port=I2C_NUM_1;
        cfg.pin_vsync=pins::vsync;
        cfg.pin_href=pins::href;
        cfg.pin_pclk=pins::pclk;
        cfg.pin_d0=pins::data[0]; cfg.pin_d1=pins::data[1];
        cfg.pin_d2=pins::data[2]; cfg.pin_d3=pins::data[3];
        cfg.pin_d4=pins::data[4]; cfg.pin_d5=pins::data[5];
        cfg.pin_d6=pins::data[6]; cfg.pin_d7=pins::data[7];
        cfg.pixel_format=PIXFORMAT_JPEG;
        cfg.frame_size=FRAMESIZE_QVGA;
        cfg.jpeg_quality=14;
        cfg.fb_count=2;
        cfg.fb_location=CAMERA_FB_IN_PSRAM;
        cfg.grab_mode=CAMERA_GRAB_LATEST;
        if (covered() || esp_camera_init(&cfg)!=ESP_OK) return false;
        ready=true;
        auto* sensor=esp_camera_sensor_get();
        if(!sensor || sensor->id.PID!=OV2640_PID || covered())return false;
#ifdef CONFIG_ROBOT_CAM_MIRROR
        if(!sensor->set_hmirror || sensor->set_hmirror(sensor,1)!=0)return false;
#endif
#ifdef CONFIG_ROBOT_CAM_FLIP
        if(covered() || !sensor->set_vflip || sensor->set_vflip(sensor,1)!=0)return false;
#endif
#if CONFIG_ROBOT_CAM_EV
        if(covered() || !sensor->set_ae_level || sensor->set_ae_level(sensor,CONFIG_ROBOT_CAM_EV)!=0)return false;
#endif
        return !covered();
    }
    bool change(framesize_t size) {
        auto* sensor=esp_camera_sensor_get();
        return !covered() && sensor && sensor->set_framesize(sensor,size)==0;
    }
    void stop() {
        if (ready) { esp_camera_deinit(); ready=false; }
        if (clock) { ledc_stop(LEDC_LOW_SPEED_MODE,LEDC_CHANNEL_2,0); clock=false; }
        if (bus) { i2c_del_master_bus(bus); bus=nullptr; }
        for (int n:{pins::sda,pins::scl,pins::pclk,pins::vsync,pins::href,pins::xclk}) floating(n);
        for (int n:pins::data) floating(n);
    }
};

struct Microphone {
    i2s_chan_handle_t rx{};
    bool enabled{};
    bool start() {
        if (covered()) return false;
        i2s_chan_config_t cfg=I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0,I2S_ROLE_MASTER);
        cfg.dma_desc_num=4;
        cfg.dma_frame_num=320;
        if (i2s_new_channel(&cfg,nullptr,&rx)!=ESP_OK) return false;
        i2s_pdm_rx_config_t pdm{};
        pdm.clk_cfg=I2S_PDM_RX_CLK_DEFAULT_CONFIG(16000);
        pdm.clk_cfg.dn_sample_mode=I2S_PDM_DSR_16S;
        pdm.slot_cfg=I2S_PDM_RX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,I2S_SLOT_MODE_MONO);
        pdm.slot_cfg.slot_mask=I2S_PDM_SLOT_LEFT;
        pdm.gpio_cfg.clk=pin(pins::pdm_clk);
        pdm.gpio_cfg.din=pin(pins::pdm_data);
        pdm.gpio_cfg.invert_flags.clk_inv=false;
        if (i2s_channel_init_pdm_rx_mode(rx,&pdm)!=ESP_OK ||
            gpio_set_pull_mode(pin(pins::pdm_data),GPIO_FLOATING)!=ESP_OK || covered()) return false;
        enabled=i2s_channel_enable(rx)==ESP_OK;
        return enabled;
    }
    void stop() {
        if (enabled) { i2s_channel_disable(rx); enabled=false; }
        if (rx) { i2s_del_channel(rx); rx=nullptr; }
        floating(pins::pdm_clk);
        floating(pins::pdm_data);
    }
};
}

void imaging(void*) {
#ifndef CONFIG_ROBOT_CAM_COMPATIBLE
    vTaskDelete(nullptr);
    return;
#endif
    Camera cam;
    bool vga=false;
    int skip=0;
    Ms next=0, identify_at=0, last_frame=0;
    Media prior{};
    for (;;) {
        auto m=rt.node.capture();
        if (!m.fps || covered()) {
            if (cam.ready) cam.stop();
            vTaskDelay(pdMS_TO_TICKS(15));
            continue;
        }
        if (!cam.ready) {
            if (!cam.start()) {
                cam.stop();
                if (!covered() && same(m,rt.node.capture())) fault();
                continue;
            }
            skip=2;
            vga=false;
            next=last_frame=millis();
            prior=m;
        }
        if (!same(m,prior)) { skip=2; prior=m; next=millis(); }
        Ms now=millis();
        if (!skip && now<next) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        if (!vga && !skip && m.identify && now>=identify_at) {
            if (!cam.change(FRAMESIZE_VGA)) { cam.stop(); if (!covered()) fault(); continue; }
            vga=true;
            skip=2; // discard queued / transitional images
            last_frame=now;
        }
        // v2.1.3's public fb_get waits four seconds. Its pinned HAL exposes the same
        // frame queue with a bounded wait and fb_return releases the lease.
        auto* frame=cam_take(pdMS_TO_TICKS(20));
        if (!frame) {
            if (millis()-last_frame>1800) { cam.stop(); if (!covered()) fault(); }
            continue;
        }
        last_frame=millis();
        const bool allowed=!covered() && same(m,rt.node.capture());
        if (allowed && !skip) rt.mail.jpeg(m,View(frame->buf,frame->len),last_frame);
        esp_camera_fb_return(frame);
        if (!allowed) continue;
        if (skip) { --skip; continue; }
        next=last_frame+1000/m.fps;
        if (vga) {
            if (!cam.change(FRAMESIZE_QVGA)) { cam.stop(); if (!covered()) fault(); continue; }
            vga=false;
            skip=2;
            identify_at=last_frame+10000;
        }
    }
}
void microphone(void*) {
    Microphone mic;
    Vad gate;
    Pcm data{};
    Media previous{};
    size_t used=0;
    int errors=0;
    for (;;) {
        auto m=rt.node.capture();
        if (!m.recording || covered() || (mic.enabled && !same(previous,m))) {
            if (mic.enabled) mic.stop();
            gate.reset(); used=0; errors=0;
            data.fill(0);
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        if (!mic.enabled) {
            if (!mic.start()) {
                mic.stop();
                if (!covered() && same(m,rt.node.capture())) fault();
                continue;
            }
            previous=m;
        }
        size_t n=0;
        esp_err_t e=i2s_channel_read(mic.rx,data.data()+used,data.size()-used,&n,25);
        if ((e!=ESP_OK && e!=ESP_ERR_TIMEOUT) || !n) {
            if (++errors>8) { mic.stop(); if (!covered()) fault(); }
            continue;
        }
        errors=0;
        used+=n;
        if (used<data.size()) continue;
        if (!covered() && same(m,rt.node.capture()) && gate.accept(data)){
#ifdef CONFIG_ROBOT_LEVEL_MIC
            gate.condition(data);
#endif
            if(!covered() && same(m,rt.node.capture()))rt.mail.pcm(m,data,millis());
        }
        used=0;
    }
}
}
