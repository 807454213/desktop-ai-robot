#include "core/display.hpp"
#include <cstdio>
#include <cmath>

namespace device {
namespace {
constexpr unsigned slots=95+256+0x6c00+240;
constexpr Pixel rgb(int r,int g,int b) {
    return Pixel(((r&248)<<8)|((g&252)<<3)|(b>>3));
}
constexpr auto night=rgb(7,15,26), ink=rgb(241,248,245), grey=rgb(135,164,181);
constexpr auto mint=rgb(101,241,199), blue=rgb(116,192,255), peach=rgb(254,158,129);
constexpr auto amber=rgb(255,194,95), muted=rgb(36,55,73), dark=rgb(17,32,49);
uint32_t crc(View data) {
    uint32_t c=~0u;
    for (uint8_t b:data) {
        c^=b;
        for (int i=0;i<8;i++) c=(c>>1)^(0xedb88320u&(0u-(c&1)));
    }
    return ~c;
}
// Consume strictly within the NUL-terminated snapshot. Invalid encodings never index the font.
uint32_t decode(const char*& str) {
    const uint8_t c=uint8_t(*str++);
    if (c<128) return c;
    if (c<0xc2 || c>0xf4) return '?';
    const int count=c<0xe0?1:c<0xf0?2:3;
    uint32_t x=c&(0x7fu>>(count+1));
    for (int i=0;i<count;i++) {
        const uint8_t t=uint8_t(*str);
        if ((t&0xc0)!=0x80) return '?';
        ++str;
        x=(x<<6)|(t&63);
    }
    return x<0x80 || (count>=2 && x<0x800) || count==3 || (x>=0xd800 && x<0xe000)?'?':x;
}
int width(uint32_t rune) { return rune<128?8:16; }
int measure(const char* text) {
    int n=0;
    while (*text) n+=width(decode(text));
    return n;
}
struct Paint {
    Canvas c;
    const Font& font;
    void box(int x,int y,int w,int h,Pixel color) {
        int left=std::max(x,0), right=std::min(x+w,screen_width);
        if (right<=left) return;
        for (int row=std::max(y,0);row<std::min(y+h,screen_height);++row)
            std::fill_n(c.data()+screen_width*row+left,right-left,color);
    }
    void pill(int x,int y,int w,int h,int r,Pixel color) {
        r=std::min(r,std::min(w,h)/2);
        if (r<=0) { box(x,y,w,h,color); return; }
        box(x,y+r,w,h-r*2,color);
        for (int i=0;i<r;++i) {
            const int dy=r-i;
            int a=r;
            while (a*a+dy*dy>r*r) --a;
            const int skip=r-a;
            box(x+skip,y+i,w-2*skip,1,color);
            box(x+skip,y+h-1-i,w-2*skip,1,color);
        }
    }
    void dot(int x,int y,int radius,Pixel color) {
        pill(x-radius,y-radius,2*radius+1,2*radius+1,radius,color);
    }
    void curve(int x,int y,int half,int bend,int radius,Pixel color) {
        for (int t=-half;t<=half;++t)
            dot(x+t,y+(bend*t*t)/(half*half),radius,color);
    }
    void letter(int x,int y,uint32_t code,Pixel color,int scale) {
        const auto* row=font.glyph(code);
        const int w=width(code);
        if (!row) {
            if (code!=' ') { box(x,y,w*scale,14*scale,color); box(x+1,y+1,w*scale-2,14*scale-2,night); }
            return;
        }
        for (int i=0;i<16;++i) for (int j=0;j<w;++j)
            if (row[i*2+j/8]&(0x80>>(j&7))) box(x+j*scale,y+i*scale,scale,scale,color);
    }
    void text(int x,int y,const char* s,Pixel color,int scale=1,int end=314) {
        while (*s) {
            uint32_t code=decode(s);
            if (x+width(code)*scale>end) return;
            letter(x,y,code,color,scale);
            x+=width(code)*scale;
        }
    }
    void center(int y,const char* s,Pixel color,int scale=1) {
        text(std::max(5,screen_width/2-measure(s)*scale/2),y,s,color,scale);
    }
    void paragraph(const char* text, Ms age) {
        auto lines=[&](const char* p,int skip) {
            int x=16, row=0;
            while (*p) {
                uint32_t code=decode(p);
                if (code=='\n' || x+width(code)>304) { x=16; ++row; }
                if (code=='\n' || code=='\r') continue;
                if (skip>=0 && row>=skip && row<skip+3)
                    letter(x,164+(row-skip)*21,code,ink,1);
                x+=width(code);
            }
            return row+1;
        };
        const int pages=(lines(text,-1)+2)/3;
        lines(text,3*int(age/2700%pages));
    }
    void eye(int x,int y,int h,Pixel color) {
        const int w=52;
        pill(x-w/2,y-h/2,w,h,22,color);
        if (h>35) {
            pill(x-12,y-h/2+10,8,15,4,ink);
            dot(x,y-h/2+11,2,ink);
        }
    }
    void face(const Screen& s,Ms now,int y,bool small) {
        const auto mood=s.privacy?Mood::Sleeping:s.mood;
        const Pixel color=s.privacy?amber:s.muted?blue:mint;
        const int phase=int(now%4200);
        const int blink=std::max(0,100-std::abs(phase-1930));
        // Local expressions only. No target commands or additional display ticks.
        const bool idle=!s.privacy && !s.low && !s.muted && !small && !s.gaze_x &&
                        !s.gaze_y && mood==Mood::Quiet;
        const int beat=int(now%19400);
        const int glance=idle ? std::clamp(std::min(beat-5200,6700-beat)/35,0,9)
                              -std::clamp(std::min(beat-12800,13900-beat)/40,0,7) : 0;
        const int x=screen_width/2+std::clamp(s.gaze_x/320,-14,14)+glance;
        if (mood==Mood::Happy && !small) y+=int(4*std::sin(float(now%1200)*.005236f));
        y+=int(3*std::sin(float(now%3600)*0.00174533f))-std::clamp(s.gaze_y/230,-9,9);
        if(s.look!=Look::Normal && !s.privacy && !s.muted){
            const auto lk=s.look;
            const int pulse=int(now%900);
            const int wave=std::abs(pulse-450)/60;
            const int base=small?42:58;
            for(int d:{-1,1}){
                const int ex=x+d*61;
                switch(lk){
                case Look::Drowsy:
                    pill(ex-23,y-6,46,14+wave,7,blue);
                    if(d>0)text(ex+20,y-37,"z",grey);
                    break;
                case Look::Think:
                    eye(ex+8,y-9+d*3,base-10,blue);
                    for(int i=-1;i<=1;++i)dot(x+14*i,y+24,(i+1)==pulse/300?5:3,ink);
                    break;
                case Look::Shy:
                    curve(ex,y-6,20,10,5,color);
                    for(int j=-1;j<=1;++j)pill(ex+d*9+j*8,y+15,4,9,2,peach);
                    break;
                case Look::Cheer:case Look::Celebrate:
                    if(lk==Look::Cheer && d>0)pill(ex-20,y,40,9,4,color);
                    else curve(ex,y-6-wave,22,14,5,color);
                    if(lk==Look::Celebrate){
                        int px=ex+d*39,py=y-23+wave;
                        pill(px-7,py-2,15,4,2,amber);pill(px-2,py-7,4,15,2,amber);
                    }
                    break;
                case Look::Proud:case Look::Cross:case Look::Sad:
                    pill(ex-20,y-8,40,22,10,lk==Look::Cross?amber:blue);
                    for(int j=-17;j<=17;j++)dot(ex+j,y-20+(lk==Look::Sad?d:-d)*j/3,3,color);
                    break;
                case Look::Unsure:eye(ex,y-d*6,base+d*10,color);if(d>0)text(ex+33,y-37,"?",amber,2);break;
                case Look::Surprise:eye(ex,y-5,base+16,color);break;
                case Look::Wake:eye(ex,y,std::max(10,base-3*wave),color);break;
                default:eye(ex,y,base,color);break;
                }
            }
            const int my=y+(small?25:34);
            if(lk==Look::Surprise||lk==Look::Speak) pill(x-8,my-5,16,lk==Look::Speak?6+2*wave:16,7,peach);
            else if(lk==Look::Sad||lk==Look::Cross)curve(x,my-5,10,5,2,ink);
            else if(lk!=Look::Think)curve(x+(lk==Look::Proud?7:0),my,lk==Look::Celebrate?16:11,-6,2,ink);
            return;
        }
        const int h=small?48:68;
        const int open=std::max(7,h-(h-7)*blink/100);
        for (int dir:{-1,1}) {
            const int ex=x+dir*62;
            if (idle && beat>=16900 && beat<17200 && dir==1) curve(ex,y,20,10,4,color);
            else if (mood==Mood::Sleeping) curve(ex,y,21,-5,4,color);
            else if (mood==Mood::Happy) curve(ex,y-6,20,15,6,color);
            else {
                const bool ask=mood==Mood::Curious;
                eye(ex,y-(ask?dir*6:0),std::max(7,open+(ask?dir*10:0)),color);
            }
            if (mood==Mood::Happy || s.identified)
                pill(ex+dir*11-12,y+24,24,6,3,peach);
        }
        if (mood==Mood::Listening) {
            for (int i=-2;i<=2;i++) {
                const int a=4+int((1+std::sin(float(now%800)*.007854f+i*1.2f))*7);
                pill(x+7*i-2,y+31-a/2,4,a,2,peach);
            }
        } else if (mood==Mood::Sleeping) pill(x-7,y+19,14,4,2,grey);
        else curve(x,y+(small?24:34),11,-5,2,ink);
    }
    void header(const Screen& s) {
        const auto accent=s.link==Link::None?grey:mint;
        dot(18,19,4,accent);
        text(31,11,s.link==Link::Cdc?"USB":s.link==Link::Tcp?"无线":"本地",accent);
        if (s.muted) {
            box(281,16,6,7,grey);
            for (int i=0;i<5;++i) box(287+i,16-i,1,7+i*2,grey);
            for (int i=0;i<8;++i) {
                box(296+i,15+i,2,2,peach);
                box(303-i,15+i,2,2,peach);
            }
        }
    }
    void status(const Screen& s,const char* clock) {
        char value[48]{};
        center(35,clock,ink,2);
        if (s.mv>0) {
            std::snprintf(value,sizeof(value),"RUN %d.%02d V",s.mv/1000,s.mv%1000/10);
            center(69,value,grey);
        }
        for (int i=0;i<2;i++) {
            const int v=i?s.ram:s.cpu, y=101+32*i;
            text(15,y,i?"RAM":"CPU",ink);
            pill(52,y+4,199,8,4,muted);
            if (v>=0) {
                pill(52,y+4,199*v/100,8,4,i?blue:mint);
                std::snprintf(value,sizeof(value),"%3d%%",v);
            } else std::snprintf(value,sizeof(value)," -- ");
            text(270,y,value,grey);
        }
        if (s.reset || s.drops) {
            std::snprintf(value,sizeof(value),"RST %u   RUN! %u",unsigned(s.reset),s.drops);
            center(151,value,s.drops?amber:grey);
        }
        if (s.ip) {
            const auto ip=s.ip;
            std::snprintf(value,sizeof(value),"%u.%u.%u.%u",unsigned(ip>>24),
                          unsigned(ip>>16&255),unsigned(ip>>8&255),unsigned(ip&255));
            center(169,value,mint);
        }
        if (s.text[0]) text(14,202,s.text.data(),ink,1,306);
        else center(202,s.link==Link::None?"等待电脑连接":"电脑状态",grey);
    }
};
}

bool Font::load(View file) {
    data_={};
    if (file.size()<16+32*slots || std::memcmp(file.data(),"RF16",4) ||
        u32(&file[4])!=1 || u32(&file[8])!=slots*32) return false;
    const auto raw=file.subspan(16,slots*32);
    if (crc(raw)!=u32(&file[12])) return false;
    data_=raw;
    return true;
}
const uint8_t* Font::glyph(uint32_t c) const {
    if (!available()) return nullptr;
    unsigned slot='?'-32;
    if (c>=32 && c<127) slot=c-32;
    else if (c>=0x3000 && c<0x3100) slot=95+c-0x3000;
    else if (c>=0x3400 && c<0xa000) slot=95+256+c-0x3400;
    else if (c>=0xff00 && c<0xfff0) slot=95+256+0x6c00+c-0xff00;
    return data_.data()+32*slot;
}
void draw(Canvas frame,const Screen& s,Ms now,const Font& font) {
    std::fill(frame.begin(),frame.end(),night);
    if (s.pattern && s.pattern<=6 && !s.privacy && !s.low && !s.notice && s.code<0) {
        constexpr Pixel colors[]={0,0xf800,0x07e0,0x001f,0xffff,0,0};
        std::fill(frame.begin(),frame.end(),colors[s.pattern]);
        if(s.pattern==6)for(int y=0;y<screen_height;++y)for(int x=0;x<screen_width;++x){
            if(!x||!y||x==screen_width-1||y==screen_height-1) frame[y*screen_width+x]=0xfbe0;
            else if(x%20==0 || y%20==0)frame[y*screen_width+x]=0xffff;
        }
        return;
    }
    Paint a{frame,font};
    if (!font.available()) {
        a.face(s,now,108,false);
        a.pill(146,205,28,6,3,peach);
        return;
    }
    char clock[24]="待校时";
    if (s.minutes>=0) std::snprintf(clock,sizeof(clock),"%02d:%02d",s.minutes/60,s.minutes%60);
    if (s.code>=0) {
        char code[24];
        std::snprintf(code,sizeof(code),"%03d %03d",s.code/1000,s.code%1000);
        a.center(27,"USB 配对",mint);
        a.pill(12,65,296,78,18,dark);
        a.center(79,code,ink,3);
        a.center(171,"请核对电脑上的短码",grey);
        a.center(199,"一致后单击按键确认",mint);
        return;
    }
    a.header(s);
    if (s.low) {
        a.pill(124,74,72,42,7,peach);
        a.box(130,80,60,30,night);
        a.box(134,84,9,22,peach);
        a.box(197,86,5,18,peach);
        a.center(137,s.unknown_adc?"电压未知":"电压过低",peach,2);
        a.center(193,s.unknown_adc?"动作已锁定":"请关机充电",ink);
    } else if (s.notice) {
        a.center(56,"时间到了",now%900<520?amber:ink,2);
        a.center(107,clock,ink,3);
        a.center(194,"单击关闭",grey);
    } else if (s.status && !s.privacy && s.mode!=Mode::Meeting) a.status(s,clock);
    else {
        bool speech=s.text[0] && !s.privacy && s.mode!=Mode::Meeting;
        a.face(s,now,speech?88:109,speech);
        if (speech) {
            a.pill(6,151,308,81,13,dark);
            a.paragraph(s.text.data(),s.text_age);
        } else if (s.privacy) {
            a.pill(117,182,86,30,15,dark);
            a.center(189,"隐私模式",amber);
        } else if (s.seconds_left>=0) {
            char timer[32]{};
            std::snprintf(timer,sizeof(timer),"%02d:%02d:%02d",s.seconds_left/3600,
                          s.seconds_left/60%60,s.seconds_left%60);
            a.center(184,timer,amber,2);
        } else if (s.talking || s.mood==Mood::Listening) a.center(191,"正在听",peach);
        else if (s.mode==Mode::Meeting) a.center(191,"会议模式",blue);
        else if (s.minutes<0) a.center(192,clock,grey);
        else a.center(182,clock,ink,2);
    }
}
}
