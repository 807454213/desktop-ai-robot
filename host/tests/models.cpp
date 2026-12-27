#include "support.hpp"
#include "vision/vision.hpp"
#include "audio/audio.hpp"
#include <cmath>
#include <algorithm>

using namespace robot;
int wmain(int argc,wchar_t** argv) try {
    CHECK(argc==3);
    SetConsoleOutputCP(CP_UTF8);
    ComInit com;
    vision::Runtime ort;
    ProcessUsage stats;
    vision::Engine v(ort,argv[1]);
    audio::Transcriber asr(argv[1]);
    const auto q=test::sample_jpeg(argv[2],320,240), big=test::sample_jpeg(argv[2],640,480);
    test::rejects([&]{ vision::decode_jpeg(test::sample_jpeg(argv[2],352,264)); });
    test::rejects([&]{ vision::decode_jpeg(wire::View(q).first(60)); });
    {
        auto img=vision::decode_jpeg(q);
        auto in=vision::letterbox(img);
        CHECK(in.scale==2 && in.left==0 && in.top==80 && in.nchw.size()==3*640*640);
        CHECK(std::all_of(in.nchw.begin(),in.nchw.begin()+80*640,[](float x){return x==0;}));
        std::vector<vision::Face> candidates{{0,0,40,40,.9f,{}},{2,2,38,38,.85f,{}},{90,20,35,35,.89f,{}}};
        CHECK(vision::nms(candidates,.3f).size()==2);
    }
    CHECK(!v.detecting() && !v.identifying() && !asr.loaded());
    auto first=v.run(q,1000,true,{},true);
    CHECK(first.found && first.score>.8 && !first.enrolled);
    CHECK(first.cx>.3f && first.cx<.7f && first.cy>.20f && first.cy<.75f);
    std::cout<<"YuNet QVGA: score="<<first.score<<" center="<<first.cx<<","<<first.cy
        <<" private="<<stats.sample().private_mib<<" MiB\n";
    CHECK(!v.run(q,1200,true,{},true).enrolled);
    auto owner=v.run(big,1400,true,{},true).enrolled;
    CHECK(owner && v.identifying());
    std::cout<<"SFace VGA: 128 values, private="<<stats.sample().private_mib<<" MiB\n";
    CHECK(v.expires_at()==11400); v.expire(11399); CHECK(v.identifying());
    v.expire(11400); CHECK(!v.identifying());
    CHECK(!v.run(q,30800,true,owner,false).similarity);
    CHECK(!v.run(q,31000,true,owner,false).similarity);
    CHECK(!v.run(q,31399,true,owner,false).similarity);
    auto result=v.run(q,31400,true,owner,false);
    CHECK(result.similarity && *result.similarity>.65f);
    std::cout<<"SFace same fixture QVGA/VGA cosine="<<*result.similarity<<"\n";
    const auto pair=test::sample_jpeg(argv[2],640,480,true);
    // No multi-face enrollment. Recognition searches the detected candidates.
    CHECK(!v.run(pair,32000,true,{},true).enrolled);
    CHECK(!v.run(pair,32200,true,{},true).enrolled);
    CHECK(!v.run(pair,32400,true,{},true).enrolled);
    CHECK(!v.run(pair,34000,true,owner,false).similarity);
    CHECK(!v.run(pair,34200,true,owner,false).similarity);
    auto group=v.run(pair,34400,true,owner,false);
    CHECK(group.similarity && *group.similarity>.65f);
    auto follow=v.run(pair,34600,false,owner,false);
    CHECK(follow.found && std::abs(group.cx-follow.cx)<.05f);
    v.unload();
    CHECK(!v.detecting() && !v.identifying());
    auto pcm=test::sample_pcm(argv[2]);
    asr.begin(40000); CHECK(asr.loaded() && asr.streaming());
    Millis t=40000;
    for(size_t i=0;i<pcm.size();i+=640,t+=20)
        CHECK(!asr.feed(wire::View(pcm).subspan(i,640),t));
    auto words=asr.finish(t);
    CHECK(wide(words).size()>=5 && words.find("研究感兴趣")!=std::string::npos && !asr.streaming());
    std::cout<<"Zipformer test_wavs/0.wav: "<<words<<", private="<<stats.sample().private_mib<<" MiB\n";
    auto paths=runtime_paths();
    CHECK(paths.size()==1 && fs::equivalent(paths[0],executable_dir()/"onnxruntime.dll"));
    CHECK(asr.expires_at()==t+30000); asr.expire(t+29999); CHECK(asr.loaded());
    asr.expire(t+30000); CHECK(!asr.loaded());
    std::cout<<"after release: "<<stats.sample().private_mib<<" MiB\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
