#include "core/display.hpp"
#include "check.hpp"
#include <cstdio>
#include <vector>
#include <fstream>
#include <iostream>
#include <set>

using namespace device;
namespace {
constexpr int tile_w=screen_width+8, tile_h=screen_height+8, w=tile_w*4, h=tile_h*7;
std::vector<uint8_t> bmp(54+3*w*h,50);
void write_preview() {
    auto* b=bmp.data();
    std::fill_n(b,54,uint8_t{});
    b[0]='B'; b[1]='M';
    put32(b+2,uint32_t(bmp.size())); put32(b+10,54); put32(b+14,40);
    put32(b+18,w); put32(b+22,h); put16(b+26,1); put16(b+28,24);
    std::ofstream out("screen.bmp",std::ios::binary);
    out.write(reinterpret_cast<const char*>(b),bmp.size());
    CHECK(out);
}
void add(int i,Canvas frame) {
    for (int y=0;y<screen_height;++y) for (int x=0;x<screen_width;++x) {
        int tx=i%4*tile_w+x+4, ty=i/4*tile_h+y+4;
        auto* b=bmp.data()+54+3*((h-1-ty)*w+tx);
        auto p=frame[y*screen_width+x];
        b[0]=uint8_t((p&31)*255/31);
        b[1]=uint8_t(((p>>5)&63)*255/63);
        b[2]=uint8_t((p>>11)*255/31);
    }
}
}
int main() try {
    std::ifstream input("assets.bin",std::ios::binary);
    std::vector<uint8_t> image{std::istreambuf_iterator<char>(input),{}};
    Font f;
    CHECK(f.load(image) && f.available());
    CHECK(!std::equal(f.glyph(0x673a),f.glyph(0x673a)+32,f.glyph('?')));
    Screen s;
    std::vector<Pixel> buffer(screen_width*screen_height+2,0xa55a);
    Canvas c(buffer.data()+1,screen_width*screen_height);
    std::set<uint64_t> seen;
    int tile_index=0;
    auto render=[&](Ms t=0) {
        draw(c,s,t,f);
        CHECK(buffer.front()==0xa55a && buffer.back()==0xa55a);
        uint64_t fingerprint=0;
        for (auto px:c) fingerprint=fingerprint*131+px;
        CHECK(seen.insert(fingerprint).second);
        add(tile_index++,c);
    };
    render();
    s.link=Link::Tcp; s.minutes=10*60+35;
    s.gaze_x=2500; s.gaze_y=700; s.mood=Mood::Curious;
    render(1300);
    s.mood=Mood::Happy; s.gaze_x=s.gaze_y=0; render();
    s.mood=Mood::Listening; s.talking=true; render(601);
    s.mood=Mood::Sleeping; s.talking=false; s.privacy=true;
    render();
    s.privacy=false; s.mode=Mode::Meeting; s.muted=true; render();
    s.mode=Mode::Office; s.link=Link::Cdc; s.status=true; s.cpu=8; s.ram=37;
    s.mv=3870; s.ip=0xc0a8016d;
    std::snprintf(s.text.data(),s.text.size(),"14:30  周会");
    render();
    s.status=s.muted=false; s.mode=Mode::Home; s.mood=Mood::Quiet;
    std::snprintf(s.text.data(),s.text.size(),"倒计时已设置。休息一下，20 分钟后提醒你。");
    render();
    s.text.fill(0); s.seconds_left=1200;
    render(1930);
    s.code=4258; render();
    s.code=-1; s.low=true; render();
    s.low=false; s.notice=true; render();
    s={};s.minutes=850;s.mv=3920;s.link=Link::Cdc;s.mode=Mode::Home;
    render(6000);render(13200);render(17000);
    s.status=true;s.drops=2;s.reset=15;s.ip=0xc0a8016d;s.cpu=73;s.ram=68;render(500);
    s.status=false;s.reset=0;s.drops=0;s.text.fill(0);
    for(int i=1;i<=int(Look::Celebrate);++i){s.look=Look(i);render(876);}
    CHECK(tile_index==28);
    write_preview();
    s.look=Look::Normal;
    s.status=false;
    s.notice=false; s.text[0]='\xe4'; s.text[1]=0;
    draw(c,s,500,f);
    CHECK(buffer.front()==0xa55a && buffer.back()==0xa55a);
    image[1024]^=1;
    CHECK(!f.load(image) && !f.available());
    draw(c,s,500,f);
    CHECK(buffer.front()==0xa55a && buffer.back()==0xa55a);
    std::cout<<"28 RGB565 views and font integrity OK"<<std::endl;
} catch (const std::exception& e) { std::cerr<<e.what()<<std::endl; return 1; }
