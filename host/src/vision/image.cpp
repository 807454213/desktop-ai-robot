#include "vision/vision.hpp"
#include <turbojpeg.h>
#include <cmath>
#include <algorithm>
#include <numeric>

namespace robot::vision {
Image decode_jpeg(wire::View bytes) {
    if(bytes.size()<4 || bytes.size()>wire::jpeg_max || bytes[0]!=0xff || bytes[1]!=0xd8)
        throw std::invalid_argument("bad JPEG input");
    std::unique_ptr<void,decltype(&tj3Destroy)> handle(tj3Init(TJINIT_DECOMPRESS),tj3Destroy);
    auto h=handle.get();
    if(!h || tj3Set(h,TJPARAM_MAXPIXELS,640*480) || tj3Set(h,TJPARAM_SCANLIMIT,20) ||
       tj3Set(h,TJPARAM_MAXMEMORY,8) || tj3Set(h,TJPARAM_STOPONWARNING,1) ||
       tj3DecompressHeader(h,bytes.data(),bytes.size())) throw std::invalid_argument("invalid JPEG header");
    int w=tj3Get(h,TJPARAM_JPEGWIDTH), y=tj3Get(h,TJPARAM_JPEGHEIGHT);
    if(!((w==320 && y==240) || (w==640 && y==480)) || tj3Get(h,TJPARAM_PRECISION)!=8)
        throw std::invalid_argument("JPEG must be QVGA or VGA, 8-bit");
    Image img{w,y,wire::Bytes(size_t(w*y*3))};
    if(tj3Decompress8(h,bytes.data(),bytes.size(),img.bgr.data(),0,TJPF_BGR))
        throw std::invalid_argument("JPEG decode failed");
    return img;
}
namespace {
struct Pixel { float b,g,r; };
Pixel sample(const Image& s,float x,float y) {
    int x0=int(x), y0=int(y), x1=std::min(x0+1,s.width-1),y1=std::min(y0+1,s.height-1);
    float ax=x-x0,ay=y-y0;
    const auto p=s.bgr.data()+size_t((y0*s.width+x0)*3);
    const int dx=(x1-x0)*3,dy=(y1-y0)*s.width*3;
    auto mix=[&](int c) {
        float a=p[c]+ax*(p[c+dx]-p[c]);
        float b=p[c+dy]+ax*(p[c+dx+dy]-p[c+dy]);
        return a+ay*(b-a);
    };
    return {mix(0),mix(1),mix(2)};
}
void check(const Image& s) {
    if(s.width<=0 || s.width>640 || s.height<=0 || s.height>480 ||
       s.bgr.size()!=size_t(s.width*s.height*3)) throw std::invalid_argument("bad BGR image");
}
}
Input letterbox(const Image& src) {
    check(src);
    constexpr int side=640, plane=side*side;
    const float scale=std::min(float(side)/src.width,float(side)/src.height);
    int w=int(std::lround(src.width*scale)), h=int(std::lround(src.height*scale));
    Input in{scale,(side-w)/2,(side-h)/2,std::vector<float>(3*plane)};
    for(int y=0;y<h;++y) {
        float sy=std::clamp((y+.5f)/scale-.5f,0.f,float(src.height-1));
        for(int x=0;x<w;++x) {
            float sx=std::clamp((x+.5f)/scale-.5f,0.f,float(src.width-1));
            auto px=sample(src,sx,sy);
            auto i=(y+in.top)*side+x+in.left;
            in.nchw[i]=px.b; in.nchw[plane+i]=px.g; in.nchw[2*plane+i]=px.r;
        }
    }
    return in;
}
std::vector<Face> nms(std::vector<Face> faces,float threshold) {
    std::sort(faces.begin(),faces.end(),[](auto& a,auto& b){ return a.score>b.score; });
    if(faces.size()>512) faces.resize(512);
    std::vector<Face> kept;
    for(auto& a:faces) {
        bool overlaps=std::any_of(kept.begin(),kept.end(),[&](const auto& b) {
            float w=std::max(0.f,std::min(a.x+a.w,b.x+b.w)-std::max(a.x,b.x));
            float h=std::max(0.f,std::min(a.y+a.h,b.y+b.h)-std::max(a.y,b.y));
            return w*h>threshold*(a.w*a.h+b.w*b.h-w*h);
        });
        if(!overlaps) kept.push_back(a);
    }
    return kept;
}
std::vector<float> aligned_rgb(const Image& img,const Face& f) {
    check(img);
    // Five reference landmarks for the 112 px SFace crop. Fit a similarity
    // (rotation, scale, translation) by least squares, then sample backwards.
    constexpr std::array<Point,5> dst{{{38.2946f,51.6963f},{73.5318f,51.5014f},
        {56.0252f,71.7366f},{41.5493f,92.3655f},{70.7299f,92.2041f}}};
    Point p{},q{};
    for(int i=0;i<5;++i) {
        p.x+=f.points[i].x/5; p.y+=f.points[i].y/5;
        q.x+=dst[i].x/5; q.y+=dst[i].y/5;
    }
    float dot=0,cross=0,sum=0;
    for(int i=0;i<5;++i) {
        float x=f.points[i].x-p.x,y=f.points[i].y-p.y,u=dst[i].x-q.x,v=dst[i].y-q.y;
        dot+=x*u+y*v; cross+=x*v-y*u; sum+=x*x+y*y;
    }
    float denom=dot*dot+cross*cross;
    if(!std::isfinite(denom) || denom<1 || sum<1) throw std::invalid_argument("invalid landmarks");
    float a=dot*sum/denom,b=cross*sum/denom;
    constexpr int side=112,plane=side*side;
    std::vector<float> out(3*plane);
    for(int y=0;y<side;++y) for(int x=0;x<side;++x) {
        float sx=p.x+a*(x-q.x)+b*(y-q.y), sy=p.y-b*(x-q.x)+a*(y-q.y);
        if(!(sx>=0 && sx<=img.width-1 && sy>=0 && sy<=img.height-1)) continue;
        auto px=sample(img,sx,sy);
        auto i=y*side+x;
        out[i]=px.r; out[i+plane]=px.g; out[i+plane*2]=px.b;
    }
    return out;
}
float cosine(const Embedding& a,const Embedding& b) {
    auto dot=[](auto& u,auto& v){return std::inner_product(u.begin(),u.end(),v.begin(),0.f);};
    auto norm=std::sqrt(dot(a,a)*dot(b,b));
    if(!std::isfinite(norm) || !(norm>0)) throw std::invalid_argument("invalid identity");
    return std::clamp(dot(a,b)/norm,-1.f,1.f);
}
}
