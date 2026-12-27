#include "board/hardware.hpp"
#include "board/pins.hpp"
#include "core/display.hpp"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_partition.h"
#include "esp_lcd_panel_io_interface.h"

namespace device::board {
namespace {
constexpr unsigned rows=12, pixels=screen_width*screen_height, stripe=rows*screen_width;
constexpr auto speed=LEDC_LOW_SPEED_MODE;
// esp_lcd's default SPI parameter path polls forever. Keep the stock ST7789
// panel implementation, but put every command and DMA transfer on a timed queue.
// The descriptor and bounce buffer outlive this task even after a timeout.
struct Bus : esp_lcd_panel_io_t {
    spi_device_handle_t device{};
    spi_transaction_t tx{};
    bool init() {
        tx_param=tx_color=send;
        gpio_config_t dc{};
        dc.pin_bit_mask=1ULL<<pins::dc;
        dc.mode=GPIO_MODE_OUTPUT;
        if (gpio_config(&dc)!=ESP_OK) return false;
        spi_device_interface_config_t cfg{};
        cfg.mode=0;
        cfg.spics_io_num=-1;
        cfg.clock_speed_hz=20000000;
        cfg.queue_size=1;
        cfg.flags=SPI_DEVICE_HALFDUPLEX;
        return spi_bus_add_device(SPI2_HOST,&cfg,&device)==ESP_OK;
    }
    esp_err_t transfer(bool data,const void* bytes,size_t n) {
        if (gpio_set_level(pin(pins::dc),data)!=ESP_OK) return ESP_FAIL;
        tx={};
        tx.length=8*n;
        if (n<=sizeof(tx.tx_data)) {
            tx.flags=SPI_TRANS_USE_TXDATA;
            std::memcpy(tx.tx_data,bytes,n);
        } else {
            // Only pixel stripes use the external pointer. It always points to internal DMA RAM.
            tx.tx_buffer=bytes;
        }
        constexpr auto timeout=pdMS_TO_TICKS(40);
        auto err=spi_device_queue_trans(device,&tx,timeout);
        if (err!=ESP_OK) return err;
        spi_transaction_t* completed{};
        err=spi_device_get_trans_result(device,&completed,timeout);
        return err==ESP_OK && completed!=&tx ? ESP_FAIL : err;
    }
    static esp_err_t send(esp_lcd_panel_io_t* base,int cmd,const void* bytes,size_t n) {
        auto& self=*static_cast<Bus*>(base);
        const uint8_t opcode=uint8_t(cmd);
        if (cmd>=0) {
            auto err=self.transfer(false,&opcode,1);
            if (err!=ESP_OK) return err;
        }
        return n?self.transfer(true,bytes,n):ESP_OK;
    }
};
bool init_led() {
    if (!CONFIG_ROBOT_BACKLIGHT_PERCENT) return true;
    ledc_timer_config_t t{};
    t.speed_mode=speed; t.timer_num=LEDC_TIMER_2; t.duty_resolution=LEDC_TIMER_8_BIT;
    t.freq_hz=5000; t.clk_cfg=LEDC_USE_APB_CLK;
    ledc_channel_config_t cfg{};
    cfg.speed_mode=speed; cfg.channel=LEDC_CHANNEL_3; cfg.timer_sel=LEDC_TIMER_2;
    cfg.gpio_num=pins::bl;
    return ledc_timer_config(&t)==ESP_OK && ledc_channel_config(&cfg)==ESP_OK;
}
bool brightness(int percent) {
    if (!CONFIG_ROBOT_BACKLIGHT_PERCENT) return false;
    int duty=255*std::clamp(percent,0,int(CONFIG_ROBOT_BACKLIGHT_PERCENT))/100;
    if (ledc_set_duty(speed,LEDC_CHANNEL_3,duty)!=ESP_OK || ledc_update_duty(speed,LEDC_CHANNEL_3)!=ESP_OK) {
        ledc_stop(speed,LEDC_CHANNEL_3,0);
        return false;
    }
    return duty>0;
}
struct Panel {
    esp_lcd_panel_handle_t handle{};
    Bus io{};
    esp_partition_mmap_handle_t mapping{};
    Pixel* prior{};
    Pixel* back{};
    Pixel* dma{};
    Font font;
    bool initial{true};
    bool init() {
        auto frames=static_cast<Pixel*>(heap_caps_malloc(pixels*4,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
        dma=static_cast<Pixel*>(heap_caps_malloc(stripe*2,MALLOC_CAP_DMA|MALLOC_CAP_INTERNAL));
        if (!frames || !dma || !init_led()) return false;
        prior=frames;
        back=frames+pixels;
        auto* assets=esp_partition_find_first(ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_ANY,"assets");
        const void* base{};
        if (assets && esp_partition_mmap(assets,0,assets->size,ESP_PARTITION_MMAP_DATA,&base,&mapping)==ESP_OK)
            font.load(View(static_cast<const uint8_t*>(base),assets->size));
        spi_bus_config_t bus{};
        bus.mosi_io_num=pins::mosi;
        bus.miso_io_num=-1;
        bus.sclk_io_num=pins::sclk;
        bus.quadwp_io_num=bus.quadhd_io_num=-1;
        bus.max_transfer_sz=stripe*2;
        if (spi_bus_initialize(SPI2_HOST,&bus,SPI_DMA_CH_AUTO)!=ESP_OK) return false;
        if (!io.init()) return false;
        esp_lcd_panel_dev_config_t dev{};
        dev.reset_gpio_num=-1; // RC reset, then SWRESET
        dev.rgb_ele_order=LCD_RGB_ELEMENT_ORDER_RGB;
        dev.data_endian=LCD_RGB_DATA_ENDIAN_BIG;
        dev.bits_per_pixel=16;
        return esp_lcd_new_panel_st7789(&io,&dev,&handle)==ESP_OK &&
               esp_lcd_panel_reset(handle)==ESP_OK && esp_lcd_panel_init(handle)==ESP_OK &&
               esp_lcd_panel_invert_color(handle,true)==ESP_OK &&
               esp_lcd_panel_swap_xy(handle,true)==ESP_OK &&
               esp_lcd_panel_mirror(handle,true,false)==ESP_OK;
    }
    bool paint(const Screen& s,Ms now) {
        draw(Canvas(back,pixels),s,now,font);
        for (unsigned y=0;y<screen_height;y+=rows) {
            Pixel* src=back+y*screen_width;
            if (!initial && !std::memcmp(src,prior+y*screen_width,stripe*2)) continue;
            for (unsigned i=0;i<stripe;++i) dma[i]=__builtin_bswap16(src[i]);
            if (esp_lcd_panel_draw_bitmap(handle,0,y,screen_width,y+rows,dma)!=ESP_OK) return false;
        }
        std::swap(back,prior);
        if (initial) {
            if (esp_lcd_panel_disp_on_off(handle,true)!=ESP_OK) return false;
            initial=false;
        }
        return true;
    }
};
}
void panel(void*) {
    static Panel p;
    auto& node=rt.node;
    if (!p.init()) { vTaskDelete(nullptr); return; }
    int prior=-1;
    bool lit=false;
    while (!node.shutting_down.load()) {
        Screen s;
        Ms now;
        {
            std::lock_guard guard(node.lock);
            now=millis();
            s=node.state.screen(now);
        }
        if (!p.paint(s,now)) break;
        int duty=CONFIG_ROBOT_BACKLIGHT_PERCENT;
        if (s.mode==Mode::Meeting && !s.notice && s.code<0) duty/=6;
        if (s.notice && s.muted && now%900<300) duty/=3;
        if (duty!=prior) { lit=brightness(duty); prior=duty; }
        node.screen_ok=p.font.available() && (!duty || lit);
        if (lit && node.screen_ok && s.code>=0) {
            std::lock_guard guard(node.lock);
            node.state.code_shown(s.code);
        }
        vTaskDelay(pdMS_TO_TICKS(s.mode==Mode::Meeting && !s.notice?120:48));
    }
    node.screen_ok=false;
    brightness(0);
    vTaskDelete(nullptr);
}
}
