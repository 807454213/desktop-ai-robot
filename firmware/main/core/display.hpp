#pragma once
#include "core/control.hpp"

namespace device {
using Pixel=uint16_t;
constexpr int screen_width=320, screen_height=240;
using Canvas=std::span<Pixel,screen_width*screen_height>;
class Font {
    View data_{};
public:
    bool load(View image);
    const uint8_t* glyph(uint32_t code) const;
    bool available() const { return !data_.empty(); }
};
// Returns host-endian RGB565 in the caller's buffer. SPI byte swapping is confined to the panel.
void draw(Canvas frame, const Screen& state, Ms now, const Font& font);
}
