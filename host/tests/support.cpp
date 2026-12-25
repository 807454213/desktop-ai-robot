#include "support.hpp"
#include <wincodec.h>
#include <wrl/client.h>
#include <turbojpeg.h>
#include <fstream>
#include <cstring>
#include <memory>

namespace robot::test {
using Microsoft::WRL::ComPtr;
wire::Bytes sample_jpeg(const fs::path& root,int w,int h,bool two_faces) {
    ComPtr<IWICImagingFactory> factory;
    CHECK(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))));
    ComPtr<IWICBitmapDecoder> decoder;
    CHECK(SUCCEEDED(factory->CreateDecoderFromFilename((root/L"astronaut.png").c_str(),nullptr,
        GENERIC_READ,WICDecodeMetadataCacheOnLoad,&decoder)));
    ComPtr<IWICBitmapFrameDecode> img;
    CHECK(SUCCEEDED(decoder->GetFrame(0,&img)));
    ComPtr<IWICFormatConverter> cv;
    CHECK(SUCCEEDED(factory->CreateFormatConverter(&cv)));
    CHECK(SUCCEEDED(cv->Initialize(img.Get(),GUID_WICPixelFormat24bppBGR,WICBitmapDitherTypeNone,
        nullptr,0,WICBitmapPaletteTypeCustom)));
    ComPtr<IWICBitmapClipper> crop;
    CHECK(SUCCEEDED(factory->CreateBitmapClipper(&crop)));
    WICRect area{56,4,360,270};
    CHECK(SUCCEEDED(crop->Initialize(cv.Get(),&area)));
    ComPtr<IWICBitmapScaler> scaled;
    CHECK(SUCCEEDED(factory->CreateBitmapScaler(&scaled)));
    CHECK(SUCCEEDED(scaled->Initialize(crop.Get(),w,h,WICBitmapInterpolationModeLinear)));
    wire::Bytes pixels(size_t(w*h*3));
    CHECK(SUCCEEDED(scaled->CopyPixels(nullptr,w*3,UINT(pixels.size()),pixels.data())));
    if(two_faces) {
        const int half_w=w/2, half_h=h/2;
        wire::Bytes group(pixels.size(),25);
        for(int y=0;y<half_h;++y) for(int x=0;x<half_w;++x) {
            const auto* src=pixels.data()+3*(2*y*w+2*x);
            for(int offset:{0,half_w})
                std::copy_n(src,3,group.data()+3*((y+h/4)*w+x+offset));
        }
        pixels.swap(group);
    }
    std::unique_ptr<void,decltype(&tj3Destroy)> enc(tj3Init(TJINIT_COMPRESS),tj3Destroy);
    CHECK(enc && tj3Set(enc.get(),TJPARAM_QUALITY,89)==0 && tj3Set(enc.get(),TJPARAM_SUBSAMP,TJSAMP_420)==0);
    unsigned char* out=nullptr;
    size_t n=0;
    CHECK(!tj3Compress8(enc.get(),pixels.data(),w,0,h,TJPF_BGR,&out,&n));
    std::unique_ptr<void,decltype(&tj3Free)> mem(out,tj3Free);
    CHECK(n>0 && n<=wire::jpeg_max);
    return wire::Bytes(out,out+n);
}
wire::Bytes sample_pcm(const fs::path& root) {
    std::ifstream f(root/L"sherpa-onnx-streaming-zipformer-zh-14M-2023-02-23/test_wavs/0.wav",std::ios::binary);
    CHECK(f);
    wire::Bytes b{std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()};
    CHECK(b.size()>44 && !memcmp(b.data(),"RIFF",4) && !memcmp(b.data()+8,"WAVE",4));
    bool valid=false;
    for(size_t at=12;at+8<=b.size();) {
        auto n=wire::le32(b,at+4);
        CHECK(n<=b.size()-at-8);
        if(!memcmp(b.data()+at,"fmt ",4)) {
            valid=n>=16 && wire::le16(b,at+8)==1 && wire::le16(b,at+10)==1 &&
                  wire::le32(b,at+12)==16000 && wire::le16(b,at+22)==16;
        } else if(!memcmp(b.data()+at,"data",4)) {
            CHECK(valid && n>=32000 && n<=480000);
            wire::Bytes samples(b.begin()+at+8,b.begin()+at+8+n);
            samples.resize((n+639)/640*640);
            return samples;
        }
        at+=8+n+(n&1);
    }
    throw std::runtime_error("no sample PCM");
}
}
