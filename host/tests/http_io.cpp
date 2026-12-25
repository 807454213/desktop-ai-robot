// Deliberately local: no server certificate, account, microphone or external DNS.
// The release URL parser still rejects HTTP, including this test listener.
#include <winsock2.h>
#include "desktop/http_io.hpp"
#include "audio/cloud.hpp"
#include "protocol/tls.hpp"
#include "speech_data.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>

namespace {
using namespace robot;
using namespace robot::desktop;
using namespace robot::test;
using namespace robot::audio::cloud;
using namespace robot::wire;
using Transfer=robot::desktop::detail::Transfer;
struct Socket {
    SOCKET fd;
    ~Socket(){if(fd!=INVALID_SOCKET) closesocket(fd);}
    void send_all(std::string_view data) const {
        while(!data.empty()) {
            int n=send(fd,data.data(),int(std::min<size_t>(data.size(),8191)),0);
            CHECK(n>0);data.remove_prefix(n);
        }
    }
};
void run(bool tts,int status,std::string_view mime,std::string response,VoiceStatus expected) {
    std::cout<<"test "<<(tts?"tts":"asr")<<" status="<<status<<" response="<<response.size()<<std::endl;
    Socket listener{socket(AF_INET,SOCK_STREAM,IPPROTO_TCP)};
    CHECK(listener.fd!=INVALID_SOCKET);
    sockaddr_in a{};a.sin_family=AF_INET;a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    CHECK(!bind(listener.fd,reinterpret_cast<sockaddr*>(&a),sizeof(a)) && !listen(listener.fd,2));
    int len=sizeof(a);CHECK(!getsockname(listener.fd,reinterpret_cast<sockaddr*>(&a),&len));
    auto port=ntohs(a.sin_port);
    CHECK(!safe_url(L"http://127.0.0.1:"+std::to_wstring(port)+L"/voice"));
    auto destroy=[](Transfer* t){t->close();};
    std::unique_ptr<Transfer,decltype(destroy)> t(new Transfer,destroy);
    t->kind=tts?Transfer::Kind::SpeechSse:Transfer::Kind::SpeechJson;
    t->session=WinHttpOpen(L"RobotHostLocalTest",WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,WINHTTP_FLAG_ASYNC);
    CHECK(t->session && WinHttpSetTimeouts(t->session,1000,1000,2000,2000));
    t->conn=WinHttpConnect(t->session,L"127.0.0.1",port,0);
    CHECK(t->conn);
    t->req=WinHttpOpenRequest(t->conn,L"POST",L"/voice",nullptr,nullptr,nullptr,WINHTTP_FLAG_REFRESH);
    CHECK(t->req);
    std::string token="test-only-no-account";
    const auto body=tts?tts_request(L"测试声音"):asr_request(Bytes(status==200?max_input:640,1));
    t->send(std::string(body),token);
    WSAPOLLFD ready{listener.fd,POLLRDNORM,0};
    CHECK(WSAPoll(&ready,1,2000)>0);
    Socket peer{accept(listener.fd,nullptr,nullptr)};
    CHECK(peer.fd!=INVALID_SOCKET);
    DWORD timeout=2500;
    for(auto key:{SO_RCVTIMEO,SO_SNDTIMEO})
        CHECK(!setsockopt(peer.fd,SOL_SOCKET,key,reinterpret_cast<const char*>(&timeout),sizeof(timeout)));
    std::string request,header;
    size_t pos=0;
    while(!pos || request.size()<pos+body.size()) {
        char chunk[4096];int n=recv(peer.fd,chunk,sizeof(chunk),0);
        CHECK(n>0);request.append(chunk,n);
        CHECK(request.size()<=body.size()+8192);
        if(!pos) {
            auto marker=request.find("\r\n\r\n");
            if(marker==request.npos) continue;
            pos=marker+4;
            header=request.substr(0,pos);
            std::transform(header.begin(),header.end(),header.begin(),[](unsigned char c){return char(std::tolower(c));});
            if(header.find("expect: 100-continue")!=header.npos)
                peer.send_all("HTTP/1.1 100 Continue\r\n\r\n");
        }
    }
    CHECK(request.substr(pos)==body && header.starts_with("post /voice http/1.1\r\n"));
    CHECK(header.find("\r\nauthorization: bearer "+token+"\r\n")!=header.npos &&
          header.find("content-type: application/json; charset=utf-8")!=header.npos);
    CHECK((header.find("x-dashscope-sse: enable")!=header.npos)==tts);
    CHECK((header.find("accept: text/event-stream")!=header.npos)==tts);
    const auto deadline=now_ms()+3000;
    std::string reply="HTTP/1.1 "+std::to_string(status)+" test\r\nContent-Type: "+std::string(mime);
    if(status==307) reply+="\r\nLocation: http://127.0.0.1:"+std::to_string(port)+"/must-not-follow";
    const bool chunked=tts && !response.empty() && status==200;
    if(chunked) reply+="\r\nTransfer-Encoding: chunked";
    else reply+="\r\nContent-Length: "+std::to_string(response.size());
    reply+="\r\nConnection: close\r\n\r\n";
    peer.send_all(reply);
    // The server responds once the bytes arrive, independently of the client
    // receiving its native SENDREQUEST_COMPLETE callback.
    while(t->status.load()!=WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE) {
        if(now_ms()>=deadline) std::cerr<<"send callback status="<<t->status.load()<<" refs="<<t->refs.load()<<"\n";
        CHECK(now_ms()<deadline);Sleep(1);
    }
    CHECK(!t->advance(now_ms()));
    // Split SSE labels, UTF-8 text and base64 across the actual WinHTTP reads.
    auto send_part=[&](std::string_view data) {
        if(chunked) {
            char hex[24];
            auto [end,ec]=std::to_chars(hex,hex+sizeof(hex),data.size(),16);
            CHECK(ec==std::errc{});
            peer.send_all(std::string(hex,end)+"\r\n");
        }
        peer.send_all(data);
        if(chunked) peer.send_all("\r\n");
    };
    size_t sent=0;
    for(size_t k:{1,2,7,13,113,1061,8191}) {
        if(sent>=response.size() || status!=200) break;
        auto n=std::min(k,response.size()-sent);
        send_part(std::string_view(response).substr(sent,n));sent+=n;
        Sleep(1);CHECK(!t->advance(now_ms()));
    }
    if(sent<response.size()) send_part(std::string_view(response).substr(sent));
    if(chunked) peer.send_all("0\r\n\r\n");
    shutdown(peer.fd,SD_SEND);
    std::optional<std::string> result;
    while(!result) { CHECK(now_ms()<deadline);result=t->advance(now_ms());Sleep(1); }
    CHECK(t->outcome==expected);
    if(expected==VoiceStatus::Ok) {
        CHECK(*result==response);
        if(tts) CHECK(speech(*result).size()==32000);
        else CHECK(transcript(*result)=="倒计时五分钟。");
    } else CHECK(result->empty());
    if(status==307) CHECK(!WSAPoll(&ready,1,50));
}
}
int main() try {
    robot::wire::Winsock ws;
    run(false,200,"application/json; charset=UTF-8",
        R"({"choices":[{"finish_reason":"stop","message":{"role":"assistant","content":"倒计时五分钟。"}}]})",VoiceStatus::Ok);
    run(true,200,"text/event-stream; charset=utf-8",stream_body(Bytes(48000,55)),VoiceStatus::Ok);
    run(false,401,"application/json","{}",VoiceStatus::Key);
    run(true,403,"application/json","{}",VoiceStatus::Key);
    run(true,429,"application/json","{}",VoiceStatus::Throttled);
    run(true,307,"text/plain","",VoiceStatus::Network);
    run(true,200,"application/json","",VoiceStatus::BadResponse);
    run(false,200,"application/json",std::string(65537,'x'),VoiceStatus::BadResponse);
    std::cout<<"WinHTTP loopback: ASR 15 s request, split JSON/chunked SSE, auth, limit, no redirect, MIME, size OK\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<"\n";return 1;}
