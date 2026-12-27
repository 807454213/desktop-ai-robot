#include "board/hardware.hpp"
#include "board/pins.hpp"
#include "core/channel.hpp"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_wifi.h"
#include "lwip/sockets.h"
#include "lwip/tcp.h"
#include "mbedtls/platform_util.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_cdc_acm.h"
#include "tusb.h"
#include <cerrno>
#include <fcntl.h>
#include <sys/time.h>

namespace device::board {
namespace {
std::atomic<uint32_t> station_ip{};
std::atomic<uint32_t> disconnects{};
constexpr uint8_t usb_desc[]={
    TUD_CONFIG_DESCRIPTOR(1,2,0,TUD_CONFIG_DESC_LEN+TUD_CDC_DESC_LEN,
                          TUSB_DESC_CONFIG_ATT_SELF_POWERED,500),
    TUD_CDC_DESCRIPTOR(0,4,0x81,8,0x02,0x82,64)
};
// E: PC profile only, bMaxPower is in 2 mA units. J8 must be open.
// The descriptor cannot enforce pre-configuration or suspend current.
static_assert(usb_desc[8]==250);
void link_event(void*,esp_event_base_t base,int32_t id,void* arg) {
    if (base==IP_EVENT && id==IP_EVENT_STA_GOT_IP) {
        const auto& ip=static_cast<ip_event_got_ip_t*>(arg)->ip_info.ip;
        station_ip.store(ntohl(ip.addr));
    } else if (base==WIFI_EVENT && id==WIFI_EVENT_STA_DISCONNECTED) {
        station_ip.store(0);
        ++disconnects;
    }
}
void close_fd(int& fd) {
    if (fd>=0) { close(fd); fd=-1; }
}
bool nonblocking(int fd) {
    const int flags=fcntl(fd,F_GETFL,0);
    return flags>=0 && !fcntl(fd,F_SETFL,flags|O_NONBLOCK);
}
int tcp_result(int n) {
    if (n>0) return n;
    return n<0 && (errno==EAGAIN || errno==EWOULDBLOCK || errno==EINTR)?0:-1;
}
int tcp_read(void* fd,uint8_t* b,size_t n) {
    return tcp_result(recv(*static_cast<int*>(fd),b,n,0));
}
int tcp_write(void* fd,const uint8_t* b,size_t n) {
    return tcp_result(send(*static_cast<int*>(fd),b,n,0));
}
bool usb_ready() { return high(pins::usb) && tud_cdc_n_ready(0); }
int usb_read(void*,uint8_t* b,size_t n) {
    if (!usb_ready()) return -1;
    return int(tud_cdc_n_read(0,b,n));
}
int usb_write(void*,const uint8_t* b,size_t n) {
    if (!usb_ready()) return -1;
    const size_t space=std::min<size_t>(n,tud_cdc_n_write_available(0));
    int wrote=space?int(tud_cdc_n_write(0,b,space)):0;
    tud_cdc_n_write_flush(0);
    return wrote;
}

// Only called by the authenticated CDC owner. Never write the running slot,
// bootloader, assets, credential store, or partition table.
struct AppUpdate {
    esp_ota_handle_t handle{};
    const esp_partition_t* target{};
    bool armed{};
    void abort(){
        if(handle)esp_ota_abort(handle);
        handle=0;target=nullptr;
    }
    bool write(View b){
        if(!usb_ready()||rt.node.usb_trip.load()||rt.lockout||armed)return false;
        if(b[0]==upgrade::start){
            abort();
            target=esp_ota_get_next_update_partition(nullptr);
            if(!target || target==esp_ota_get_running_partition() || target->size<upgrade::get(b) ||
               esp_ota_begin(target,OTA_WITH_SEQUENTIAL_WRITES,&handle)!=ESP_OK)return false;
        }
        if(!handle||!target)return false;
        if(b[0]!=upgrade::commit)return esp_ota_write(handle,b.data()+5,b.size()-5)==ESP_OK;
        auto transfer=handle;handle=0;
        if(esp_ota_end(transfer)!=ESP_OK || !usb_ready() || rt.node.usb_trip.load() || rt.lockout)return false;
        esp_app_desc_t desc{};
        if(esp_ota_get_partition_description(target,&desc)!=ESP_OK ||
           std::memcmp(desc.project_name,"RobotDevice",12)!=0 || esp_ota_set_boot_partition(target)!=ESP_OK)return false;
        // Manual power cycle gives the user control and leaves the old slot for rollback.
        armed=true;return true;
    }
};
AppUpdate updater;
struct Usb {
    std::optional<Channel> peer;
    bool installed{};
    Ms retry{};
    bool init() {
        tinyusb_config_t config=TINYUSB_DEFAULT_CONFIG();
        config.phy.self_powered=true;
        config.phy.vbus_monitor_io=pins::usb;
        config.task.xCoreID=0;
        config.task.priority=8;
        config.descriptor.full_speed_config=usb_desc;
        if (tinyusb_driver_install(&config)!=ESP_OK) return false;
        tinyusb_config_cdcacm_t acm{};
        acm.cdc_port=TINYUSB_CDC_ACM_0;
        if (tinyusb_cdcacm_init(&acm)!=ESP_OK) { tinyusb_driver_uninstall(); return false; }
        gpio_set_pull_mode(pin(pins::usb),GPIO_FLOATING);
        gpio_set_intr_type(pin(pins::usb),GPIO_INTR_NEGEDGE);
        gpio_intr_enable(pin(pins::usb));
        return true;
    }
    void stop() {
        peer.reset();updater.abort();
        if (!installed) return;
        tud_disconnect();
        tinyusb_cdcacm_deinit(TINYUSB_CDC_ACM_0);
        tinyusb_driver_uninstall();
        installed=false;
        gpio_set_direction(pin(pins::usb),GPIO_MODE_INPUT);
        gpio_set_pull_mode(pin(pins::usb),GPIO_FLOATING);
        gpio_set_intr_type(pin(pins::usb),GPIO_INTR_NEGEDGE);
        gpio_intr_enable(pin(pins::usb));
    }
    void service() {
        if (!high(pins::usb)) { stop(); return; }
        if (!installed) {
            if (millis()<retry) return;
            installed=init();
            if (!installed) { retry=millis()+2000; return; }
        }
        // RobotHost disables both DTR and RTS. They are not a presence indicator.
        if (!usb_ready()) { peer.reset();updater.abort();return; }
        if (!peer) {
            if (!tud_cdc_n_available(0)) return;
            peer.emplace(rt.node,rt.mail,Link::Cdc,millis);
            if (!peer->start(rt.identity,rt.trust,{nullptr,usb_read,usb_write})) {
                peer.reset();
                tud_cdc_n_read_flush(0);
                return;
            }
        }
        const auto state=peer->service([](View data){return usb_ready() && save_wifi_profile(data);},
                                       [](View data){return updater.write(data);});
        if (state==Step::Continue) return;
        if (state==Step::SavePair && rt.node.screen_ok && high(pins::usb)) {
            Trust copy=rt.trust;
            if (copy.store(peer->peer()) && persist_trust(copy)) rt.trust=copy;
        }
        peer.reset();updater.abort();
        tud_cdc_n_write_clear(0);
        tud_cdc_n_read_flush(0);
    }
};

struct Wifi {
    int listener{-1},fd{-1}, profile{};
    bool initialized{}, available{};
    uint32_t losses{}, address{};
    Ms attempt_at{}, listen_at{};
    std::optional<Channel> peer;
    void close_client() { peer.reset(); close_fd(fd); }
    void stop() {
        close_client();
        close_fd(listener);
        if (initialized) esp_wifi_stop();
    }
    bool setup() {
        AccessPoint entry{};
        available=wifi_profile(0,entry) || wifi_profile(1,entry);
        mbedtls_platform_zeroize(&entry,sizeof(entry));
        if (!available || esp_netif_init()!=ESP_OK || esp_event_loop_create_default()!=ESP_OK ||
            !esp_netif_create_default_wifi_sta()) return false;
        wifi_init_config_t cfg=WIFI_INIT_CONFIG_DEFAULT();
        cfg.nvs_enable=0;
        return esp_wifi_init(&cfg)==ESP_OK &&
               esp_wifi_set_storage(WIFI_STORAGE_RAM)==ESP_OK &&
               esp_event_handler_register(WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,link_event,nullptr)==ESP_OK &&
               esp_event_handler_register(IP_EVENT,IP_EVENT_STA_GOT_IP,link_event,nullptr)==ESP_OK &&
               esp_wifi_set_mode(WIFI_MODE_STA)==ESP_OK && esp_wifi_start()==ESP_OK;
    }
    void connect_one() {
        AccessPoint item{};
        bool found=false;
        for (int i=0;i<2 && !found;++i) { found=wifi_profile(profile,item); profile^=1; }
        if (found) {
            wifi_config_t cfg{};
            std::memcpy(cfg.sta.ssid,item.ssid,sizeof(cfg.sta.ssid));
            std::memcpy(cfg.sta.password,item.password,sizeof(cfg.sta.password));
            cfg.sta.threshold.authmode=WIFI_AUTH_WPA2_PSK;
            cfg.sta.pmf_cfg.capable=true;
            if (esp_wifi_set_config(WIFI_IF_STA,&cfg)==ESP_OK) esp_wifi_connect();
            mbedtls_platform_zeroize(&cfg,sizeof(cfg));
        }
        mbedtls_platform_zeroize(&item,sizeof(item));
    }
    void listen_tcp() {
        listener=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        if (listener<0) return;
        sockaddr_in a{};
        a.sin_family=AF_INET;
        a.sin_addr.s_addr=htonl(address);
        a.sin_port=htons(CONFIG_ROBOT_PORT);
        int yes=1;
        setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof(yes));
        if (!nonblocking(listener) || bind(listener,reinterpret_cast<sockaddr*>(&a),sizeof(a)) ||
            listen(listener,1)) close_fd(listener);
    }
    void service(bool blocked) {
        if (!initialized) return;
        const auto ip=station_ip.load(), drops=disconnects.load();
        if (address!=ip || drops!=losses) {
            close_client();
            close_fd(listener);
            losses=drops;
            address=ip;
            listen_at=0;
            attempt_at=millis()+1800;
            std::lock_guard guard(rt.node.lock);
            rt.node.state.ip(ip);
        }
        if (!address) {
            if (millis()>=attempt_at) { connect_one(); attempt_at=millis()+15000; }
            return;
        }
        if (blocked || !rt.trust.paired()) { close_client(); close_fd(listener); return; }
        if (listener<0 && millis()>=listen_at) { listen_tcp(); listen_at=millis()+1000; }
        if (listener<0) return;
        if (!peer) {
            fd=accept(listener,nullptr,nullptr);
            if (fd<0) return;
            int yes=1;
            if (!nonblocking(fd) || setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&yes,sizeof(yes))) {
                close_fd(fd); return;
            }
            peer.emplace(rt.node,rt.mail,Link::Tcp,millis);
            if (!peer->start(rt.identity,rt.trust,{&fd,tcp_read,tcp_write})) { close_client(); return; }
        }
        if (peer->service()!=Step::Continue) close_client();
    }
};
}

void communications(void*) {
    // One I/O task, one active application session. USB can prove itself in parallel with TCP.
    static Wifi wifi;
    static Usb usb;
    wifi.initialized=wifi.setup();
    uint32_t epoch{};
    while (!rt.node.shutting_down) {
        usb.service();
        bool pairing;
        Media media;
        {
            std::lock_guard guard(rt.node.lock);
            pairing=rt.node.state.pairing();
            media=rt.node.state.media();
        }
        if (epoch!=media.epoch) {
            epoch=media.epoch;
            rt.mail.discard();
        }
        wifi.service(pairing || (usb.peer && usb.peer->active()));
        const bool busy=(usb.peer && usb.peer->pending()) || (wifi.peer && wifi.peer->pending());
        vTaskDelay(pdMS_TO_TICKS(busy?1:4));
    }
    usb.stop();
    wifi.stop();
    rt.mail.discard();
    vTaskDelete(nullptr);
}
}
