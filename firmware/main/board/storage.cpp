#include "board/hardware.hpp"
#include "bootloader_random.h"
#include "esp_flash_encrypt.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "esp_rom_crc.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "mbedtls/platform_util.h"

namespace device::board {
namespace {
constexpr char cfg_label[]="cfg";
int entropy(void*,uint8_t* bytes,size_t n) { esp_fill_random(bytes,n); return 0; }

struct BootEntropy {
    // This interval ends before ADC1 or Wi-Fi is initialized.
    BootEntropy() { bootloader_random_enable(); }
    ~BootEntropy() { bootloader_random_disable(); }
};
struct Store {
    nvs_handle_t h{};
    explicit Store(const char* name="robot", nvs_open_mode_t mode=NVS_READWRITE) {
        if (nvs_open_from_partition(cfg_label,name,mode,&h)!=ESP_OK) h=0;
    }
    ~Store() { if (h) nvs_close(h); }
    bool set(const char* key, View bytes) {
        return h && nvs_set_blob(h,key,bytes.data(),bytes.size())==ESP_OK && nvs_commit(h)==ESP_OK;
    }
    esp_err_t get(const char* key, std::span<uint8_t> dst,size_t& n) const {
        n=dst.size();
        return nvs_get_blob(h,key,dst.data(),&n);
    }
};
bool blank(const esp_partition_t* partition) {
    std::array<uint8_t,512> bytes;
    if (!partition) return false;
    for (size_t offset=0;offset<partition->size;offset+=bytes.size()) {
        if (esp_partition_read_raw(partition,offset,bytes.data(),bytes.size())!=ESP_OK ||
            !std::all_of(bytes.begin(),bytes.end(),[](uint8_t b){ return b==0xff; })) return false;
    }
    return true;
}
bool keys(nvs_sec_cfg_t& cfg) {
    auto* part=esp_partition_find_first(ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_DATA_NVS_KEYS,"nvs_keys");
    if (!part) return false;
    const auto err=nvs_flash_read_security_cfg(part,&cfg);
    if (err==ESP_OK) return true;
    // Never replace an unreadable pairing database, even after a failed first boot.
    if (err!=ESP_ERR_NVS_KEYS_NOT_INITIALIZED || !blank(part) ||
        !blank(esp_partition_find_first(ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_DATA_NVS,cfg_label)))
        return false;
    if (esp_flash_encryption_enabled()) return nvs_flash_generate_keys(part,&cfg)==ESP_OK;

    // IDF 5.5's default generator relies on flash encryption to diversify fixed raw blocks.
    // Development boards instead get per-device random XTS material in the IDF key format.
    // Without flash encryption physical readout of the key partition is still possible.
    static_assert(NVS_KEY_SIZE==32);
    std::array<uint8_t,68> blob;
    esp_fill_random(blob.data(),64);
    put32(&blob[64],esp_rom_crc32_le(0xffffffff,blob.data(),64));
    bool ok=esp_partition_write(part,0,blob.data(),blob.size())==ESP_OK &&
            nvs_flash_read_security_cfg(part,&cfg)==ESP_OK;
    mbedtls_platform_zeroize(blob.data(),blob.size());
    return ok;
}
}

bool init_identity(Identity& id,Trust& trust,UserPrefs& prefs) {
    BootEntropy source;
    nvs_sec_cfg_t cfg{};
    bool ready=keys(cfg) && nvs_flash_secure_init_partition(cfg_label,&cfg)==ESP_OK;
    mbedtls_platform_zeroize(&cfg,sizeof(cfg));
    if (!ready) return false;
    Store db;
    if (!db.h) return false;
    std::array<uint8_t,256> der{};
    size_t n{};
    const auto result=db.get("device",der,n);
    const bool fresh=result==ESP_ERR_NVS_NOT_FOUND;
    // If a stored identity is missing but paired hosts remain, never replace it.
    std::array<uint8_t,64> hosts{};
    size_t hosts_len{};
    const auto found=db.get("hosts",hosts,hosts_len);
    const bool trust_ok=found==ESP_ERR_NVS_NOT_FOUND ||
                        (!fresh && found==ESP_OK && hosts_len==hosts.size());
    bool ok=trust_ok && (fresh || (result==ESP_OK && n>0)) &&
            id.init(entropy,View(der).first(fresh?0:n));
    if (ok && fresh) {
        n=id.save(der);
        ok=n && db.set("device",View(der).first(n));
    }
    mbedtls_platform_zeroize(der.data(),der.size());
    if (!ok) return false;
    if (found==ESP_OK) {
        std::copy_n(hosts.begin(),32,trust.hosts[0].begin());
        std::copy_n(hosts.begin()+32,32,trust.hosts[1].begin());
    }
    std::array<uint8_t,4> p{};
    if (db.get("prefs",p,n)==ESP_OK && n==4) prefs={u16(p.data()),p[2]!=0,Mode(p[3])};
    return true;
}
bool persist_trust(const Trust& t) {
    Store db;
    std::array<uint8_t,64> buf{};
    std::copy_n(t.hosts[0].begin(),32,buf.begin());
    std::copy_n(t.hosts[1].begin(),32,buf.begin()+32);
    return db.set("hosts",buf);
}
bool persist_prefs(const UserPrefs& p) {
    Store db;
    std::array<uint8_t,4> buf{0,0,uint8_t(p.muted),uint8_t(p.mode)};
    put16(buf.data(),p.alarm);
    return db.set("prefs",buf);
}
bool save_wifi_profile(View data) {
    if(!provisioning::valid(data)) return false;
    Store s("network");
    return s.set(data[0]?"ap1":"ap0",data);
}
bool wifi_profile(int index,AccessPoint& ap) {
    Store s("network",NVS_READONLY);
    if (!s.h || index<0 || index>1) return false;
    provisioning::Profile entry;
    const auto result=s.get(index?"ap1":"ap0",entry.raw,entry.size);
    if(result==ESP_OK) {
        if(!provisioning::valid(entry.bytes()) || entry.raw[0]!=index) return false;
        ap={};
        const auto n=entry.raw[1];
        std::memcpy(ap.ssid,entry.raw.data()+2,n);
        std::memcpy(ap.password,entry.raw.data()+2+n,entry.size-2-n);
        return true;
    }
    // Profiles provisioned on blank devices before the USB setup feature.
    if(result!=ESP_ERR_NVS_NOT_FOUND) return false;
    ap={};
    size_t a=sizeof(ap.ssid),b=sizeof(ap.password);
    return nvs_get_str(s.h,index?"ssid1":"ssid0",ap.ssid,&a)==ESP_OK && a>1 &&
           nvs_get_str(s.h,index?"pass1":"pass0",ap.password,&b)==ESP_OK && b>=9 && b<=64;
}
}
