#pragma once
#include "app/console.hpp"
#include "app/resource.h"
#include <commctrl.h>
#include <shlwapi.h>
#include <objidl.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <array>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>

namespace robot::console {
namespace {
using namespace Gdiplus;
using Ink=DWORD;
constexpr Ink paper=0xffffff, bg=0xf4f7fc, ink=0x122849, muted=0x506581,
    line=0xdce5f2, quiet=0x7387a1, pale=0xeef3f9,
    accent=0x215ed6, accentHot=0x194ebd, accentDown=0x173f96,
    tint=0xe8f1ff, sky=0xa4dcff, bannerTint=0xe2efff;
Color color(Ink v) {return Color(0xff000000|v);}
struct Box { float x,y,w,h; };
int px(float x) {return int(std::lround(x));}
std::wstring label(HWND w,int id) {
    wchar_t s[256]{};
    GetDlgItemTextW(w,id,s,int(std::size(s)));
    return s;
}
void rounded(GraphicsPath& path,Box b,float r) {
    auto [x,y,w,h]=b;
    float d=std::min({2*r,w,h});
    path.AddArc(x,y,d,d,180,90);path.AddArc(x+w-d,y,d,d,270,90);
    path.AddArc(x+w-d,y+h-d,d,d,0,90);path.AddArc(x,y+h-d,d,d,90,90);
    path.CloseFigure();
}
struct Canvas {
    Graphics g;
    FontFamily chinese{L"Microsoft YaHei UI"}, latin{L"Segoe UI"};
    Canvas(HDC dc,float zoom):g(dc) {
        g.ScaleTransform(zoom,zoom);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    }
    void fill(Box b,Ink c,float radius=0,Ink edge=0,float thickness=1) {
        SolidBrush brush(color(c));
        if(!radius) {g.FillRectangle(&brush,b.x,b.y,b.w,b.h);return;}
        GraphicsPath path;rounded(path,b,radius);
        g.FillPath(&brush,&path);
        if(edge) {Pen pen(color(edge),thickness);g.DrawPath(&pen,&path);}
    }
    void text(const std::wstring& s,Box b,float size,Ink c=ink,bool bold=false,
              StringAlignment align=StringAlignmentNear,bool english=false) {
        if(b.w<=0 || s.empty())return;
        SolidBrush brush(color(c));
        Font font(english?&latin:&chinese,size,bold?FontStyleBold:FontStyleRegular,UnitPixel);
        StringFormat format(StringFormat::GenericTypographic());
        format.SetFormatFlags(StringFormatFlagsNoWrap);
        format.SetAlignment(align);format.SetLineAlignment(StringAlignmentCenter);
        format.SetTrimming(StringTrimmingEllipsisCharacter);
        g.DrawString(s.c_str(),-1,&font,RectF(b.x,b.y,b.w,b.h),&format,&brush);
    }
    void dot(float x,float y,float r,Ink c) {
        SolidBrush brush(color(c));g.FillEllipse(&brush,x-r,y-r,r*2,r*2);
    }
    void stroke(float x,float y,float u,float v,Ink c,float t=1.65f) {
        Pen p(color(c),t);p.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
        g.DrawLine(&p,x,y,u,v);
    }
    void icon(int id,float x,float y,Ink c) {
        auto state=g.Save();g.TranslateTransform(x,y);
        Pen p(color(c),1.65f);p.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
        auto bar=[&](float a,float b,float u,float v){stroke(a,b,u,v,c);};
        auto outline=[&](Box b,float r){GraphicsPath path;rounded(path,b,r);g.DrawPath(&p,&path);};
        switch(id) {
        case IDC_OVERVIEW:
            for(float i:{2.f,12.f})for(float j:{2.f,12.f})outline({i,j,6,6},1.5f);
            break;
        case IDC_DEVICE:
            outline({1,3,18,12},3);bar(7,18,13,18);bar(10,15,10,18);
            bar(7,8,7,10);bar(13,8,13,10);break;
        case IDC_LOCAL:
            bar(2,6,7,6);bar(12,6,18,6);bar(2,14,10,14);bar(15,14,18,14);
            g.DrawEllipse(&p,6,3,5,5);g.DrawEllipse(&p,10,11,5,5);break;
        case IDC_SPEECH:
            for(int i=-2;i<=2;i++) {float h=i==-1?8.f:i==1?6.f:i==0?4.f:2.f;bar(10+4.f*i,10-h,10+4.f*i,10+h);}
            break;
        case IDC_CLOUD:
            outline({2,2,16,13},4);bar(6,15,5,18);bar(5,18,10,15);
            for(int i:{6,10,14})dot(float(i),8.5f,1,c);
            break;
        case IDC_SCENE:
            bar(1,9,10,2);bar(10,2,19,9);bar(4,7,4,17);bar(16,7,16,17);bar(4,17,16,17);bar(10,13,10,17);break;
        case IDC_ENROLL:
            for(float a:{2.f,18.f})for(float b:{2.f,18.f}) {
                bar(a,b,a==2?6.f:14.f,b);bar(a,b,a,b==2?6.f:14.f);
            }
            bar(7,7,7,9);bar(13,7,13,9);g.DrawArc(&p,7,9,6,5,20,140);break;
        case IDC_IP:
            for(int i:{5,10,15})g.DrawArc(&p,10-i,18-i,i*2,i*2,230,80);
            dot(10,18,1.3f,c);break;
        case IDC_ICS:
            outline({2,4,16,14},3);bar(6,2,6,6);bar(14,2,14,6);bar(2,9,18,9);bar(6,13,9,13);break;
        case IDC_WEATHER:
            g.DrawEllipse(&p,6,6,8,8);
            for(int i=0;i<8;++i){bar(10,1,10,3);g.TranslateTransform(10,10);g.RotateTransform(45);g.TranslateTransform(-10,-10);}
            break;
        case IDC_CONNECT:bar(3,10,17,10);bar(12,5,17,10);bar(12,15,17,10);break;
        case IDC_PAIR:bar(6,2,6,7);bar(14,2,14,7);bar(3,7,17,7);g.DrawArc(&p,4,2,12,13,0,180);bar(10,15,10,19);break;
        default:
            outline({3,9,14,10},3);g.DrawArc(&p,6,1,8,10,180,180);
            bar(6,6,6,9);bar(14,6,14,9);bar(10,13,10,15);
        }
        g.Restore(state);
    }
    void badge(int id,float x,float y) {
        fill({x,y,40,40},tint,12);icon(id,x+10,y+10,accent);
    }
};

// Keep the mechanical rendering embedded in the portable executable.

struct Artwork {
    ULONG_PTR token{};
    IStream *stream{},*markStream{};
    std::unique_ptr<Bitmap> robot,mark;
    static std::unique_ptr<Bitmap> image(int id,IStream*& source) {
        auto module=GetModuleHandleW(nullptr);
        auto res=FindResourceW(module,MAKEINTRESOURCEW(id),RT_RCDATA);
        if(!res)return {};
        auto bytes=static_cast<const BYTE*>(LockResource(LoadResource(module,res)));
        if(!bytes)return {};
        source=SHCreateMemStream(bytes,SizeofResource(module,res));
        if(!source)return {};
        std::unique_ptr<Bitmap> bitmap(Bitmap::FromStream(source));
        if(!bitmap || bitmap->GetLastStatus()!=Ok)return {};
        return bitmap;
    }
    explicit Artwork(bool load) {
        GdiplusStartupInput input;
        if(GdiplusStartup(&token,&input,nullptr)!=Ok)throw std::runtime_error("GDI+");
        if(!load)return;
        robot=image(IDR_ROBOT,stream);
        mark=image(IDR_MARK,markStream);
    }
    ~Artwork() {
        mark.reset();robot.reset();
        if(markStream)markStream->Release();
        if(stream)stream->Release();
        GdiplusShutdown(token);
    }
    void logo(Canvas& c,float x,float y) {
        if(!mark)return;
        auto state=c.g.Save();
        c.g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        c.g.DrawImage(mark.get(),x,y,44.f,44.f);
        c.g.Restore(state);
    }
    void banner(Canvas& c,Box b) {
        auto& g=c.g;
        auto state=g.Save();
        GraphicsPath path;rounded(path,b,20);
        g.SetClip(&path);
        float side=b.h*.93f, x=b.x+b.w*.752f-side/2, top=b.y+b.h*.052f;
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        if(robot) {
            // Extend narrow strips of the empty studio background to the card
            // edges. Only the middle cell contains the actual product.
            ImageAttributes wrap;
            wrap.SetWrapMode(WrapModeTileFlipXY);
            float sw=float(robot->GetWidth()),sh=float(robot->GetHeight());
            float xx[]={b.x-2,x,x+side,b.x+b.w+2},yy[]={b.y-2,top,top+side,b.y+b.h+2};
            float sx[]={0,3,sw-3,sw},sy[]={0,3,sh-3,sh};
            for(int j=0;j<3;++j)for(int i=0;i<3;++i) {
                RectF dest(xx[i]-.6f,yy[j]-.6f,xx[i+1]-xx[i]+1.2f,yy[j+1]-yy[j]+1.2f);
                g.DrawImage(robot.get(),dest,sx[i],sy[j],sx[i+1]-sx[i],sy[j+1]-sy[j],UnitPixel,&wrap);
            }
        } else c.fill(b,tint);
        LinearGradientBrush mist(PointF(b.x-2,0),PointF(b.x+b.w+2,0),color(bannerTint),Color(bannerTint));
        float amount[]={0,.07f,.43f,1,1}, pos[]={0,.26f,.43f,.60f,1};
        mist.SetBlend(amount,pos,5);
        g.FillPath(&mist,&path);
        g.Restore(state);
    }
};
}
}
