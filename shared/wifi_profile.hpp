#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace provisioning {
// One atomic record per slot: slot, SSID length, SSID (UTF-8 bytes), WPA2 passphrase.
using View=std::span<const uint8_t>;
inline constexpr size_t min_size=2+1+8, max_size=2+32+63;
inline bool valid(View data) {
    if(data.size()<min_size || data.size()>max_size || data[0]>1 || !data[1] || data[1]>32 ||
       data.size()<size_t(2+data[1]+8) || data.size()>size_t(2+data[1]+63)) return false;
    auto first=data.begin()+2, split=first+data[1];
    return std::none_of(first,split,[](uint8_t b){return b==0;}) &&
           std::all_of(split,data.end(),[](uint8_t b){return b>=32 && b<=126;});
}
inline void wipe(std::span<uint8_t> bytes) noexcept {
    volatile uint8_t* p=bytes.data();
    for(size_t i=0;i<bytes.size();++i) p[i]=0;
}
struct Profile {
    std::array<uint8_t,max_size> raw{};
    size_t size{};
    Profile()=default;
    Profile(const Profile&)=delete;
    Profile& operator=(const Profile&)=delete;
    View bytes() const {return View(raw).first(size);}
    void clear() {wipe(raw);size=0;}
    ~Profile(){clear();}
    bool assign(uint8_t slot,std::string_view name,std::string_view password) {
        clear();
        if(name.empty() || name.size()>32 || password.size()<8 || password.size()>63) return false;
        raw[0]=slot;raw[1]=uint8_t(name.size());
        std::copy(name.begin(),name.end(),raw.begin()+2);
        std::copy(password.begin(),password.end(),raw.begin()+2+name.size());
        size=2+name.size()+password.size();
        if(valid(bytes()))return true;
        clear();return false;
    }
};
}
