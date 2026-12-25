#pragma once
#include <array>

namespace device::pins {
constexpr int vrun = 1, en = 2, sda = 4, scl = 5, vsync = 6, href = 7;
constexpr std::array<int, 8> data{11, 9, 8, 10, 12, 39, 17, 16};  // Y2 .. Y9
constexpr int pclk = 13, audio = 14, amp = 18, xclk = 15, dm = 19, dp = 20, key = 21;
constexpr int mosi = 35, sclk = 36, dc = 37, bl = 38, pdm_clk = 41, pdm_data = 42;
constexpr int usb = 43, privacy = 44, pan = 47, tilt = 48;
constexpr std::array all{vrun, en, sda, scl, vsync, href, data[0], data[1], data[2],
    data[3], data[4], data[5], data[6], data[7], pclk, audio, amp, xclk, dm, dp, key,
    mosi, sclk, dc, bl, pdm_clk, pdm_data, usb, privacy, pan, tilt};
static_assert(all.size() == 31 && [] {
    for (unsigned i = 0; i < all.size(); ++i) {
        const int p = all[i];
        if (p < 1 || p > 48 || p == 3 || p == 40 || p == 45 || p == 46 ||
            (p > 21 && p < 35)) return false;
        for (unsigned j = 0; j < i; ++j) if (p == all[j]) return false;
    }
    return true;
}());
}
