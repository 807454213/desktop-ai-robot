#include <winsock2.h>
#include "app/web.hpp"
#include "app/desk.hpp"
#include <charconv>
#include "app/resource.h"
#include <bcrypt.h>
#include <nlohmann/json.hpp>
#include <array>
#include <algorithm>
#include <map>
#include <thread>
#include <stdexcept>
#include <utility>

namespace robot::web {
namespace {
using namespace std::literals;
using Json=nlohmann::json;
struct Socket {
    SOCKET fd=INVALID_SOCKET;
    ~Socket(){if(fd!=INVALID_SOCKET)closesocket(fd);}
};
struct Sockets {
    Sockets(){WSADATA data{};if(WSAStartup(MAKEWORD(2,2),&data))throw std::runtime_error("winsock");}
    ~Sockets(){WSACleanup();}
};
std::string random_token() {
    std::array<UCHAR,32> buf{};
    if(BCryptGenRandom(nullptr,buf.data(),ULONG(buf.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0)
        throw std::runtime_error("session unavailable");
    std::string out;
    for(auto byte:buf) {
        constexpr auto digits="0123456789abcdef";
        out+=digits[byte>>4];out+=digits[byte&15];
    }
    return out;
}
std::string_view resource(int id) {
    auto module=GetModuleHandleW(nullptr);
    auto r=FindResourceW(module,MAKEINTRESOURCEW(id),RT_RCDATA);
    if(!r)throw std::runtime_error("missing web asset");
    auto bytes=static_cast<const char*>(LockResource(LoadResource(module,r)));
    if(!bytes)throw std::runtime_error("bad web asset");
    return {bytes,SizeofResource(module,r)};
}
bool send_all(SOCKET s,std::string_view bytes) {
    while(!bytes.empty()) {
        auto sent=send(s,bytes.data(),int(bytes.size()),0);
        if(sent<=0)return false;
        bytes.remove_prefix(size_t(sent));
    }
    return true;
}
void respond(SOCKET s,int code,std::string_view body={},std::string_view mime="text/plain") {
    std::string header="HTTP/1.1 "+std::to_string(code)+(code==200?" OK":" Error");
    header+="\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff"
        "\r\nReferrer-Policy: no-referrer\r\nCross-Origin-Resource-Policy: same-origin"
        "\r\nContent-Security-Policy: default-src 'none'; connect-src 'self'; img-src 'self' data:; "
        "style-src 'self'; script-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'"
        "\r\nContent-Type: ";
    header+=mime;
    header+="\r\nContent-Length: "+std::to_string(body.size())+"\r\n\r\n";
    if(send_all(s,header))send_all(s,body);
}
std::string encode(const State& state) {
    Json j={{"mode",int(state.mode)},{"office",state.office},{"link",state.link},
        {"editing",state.editing},{"tts",state.tts},{"asr",state.asr},{"synthesis",state.synthesis},
        {"questions",state.questions},{"calendar",state.calendar},{"weather",state.weather},
        {"owner",state.owner},{"paired",state.paired},{"used",state.used},{"limit",state.limit},
        {"localAsr",state.localAsr}};
    return j.dump();
}
constexpr std::string_view routes[]={"/api/state","/api/home","/api/office","/api/meeting",
    "/api/enable","/api/mute","/api/test","/api/native","/api/connect","/api/speech","/api/local"};
static_assert(std::size(routes)==unsigned(Call::Count));
}

struct Server::Impl {
    HWND owner;
    Sockets winsock;
    Socket listener;
    std::string authority,token=random_token();
    std::mutex mutex;
    State state;
    std::jthread worker;
    explicit Impl(HWND target):owner(target) {
        listener.fd=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        BOOL exclusive=TRUE;
        sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        int n=sizeof(addr);
        if(listener.fd==INVALID_SOCKET ||
           setsockopt(listener.fd,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<char*>(&exclusive),sizeof(exclusive)) ||
           bind(listener.fd,reinterpret_cast<sockaddr*>(&addr),n) ||
           getsockname(listener.fd,reinterpret_cast<sockaddr*>(&addr),&n) || listen(listener.fd,8))
            throw std::runtime_error("loopback unavailable");
        authority="127.0.0.1:"+std::to_string(ntohs(addr.sin_port));
        worker=std::jthread([this](std::stop_token stop){serve(stop);});
    }
    void serve(std::stop_token stop) {
        while(!stop.stop_requested()) {
            fd_set ready{};FD_ZERO(&ready);FD_SET(listener.fd,&ready);
            timeval tv{0,150000};
            if(select(0,&ready,nullptr,nullptr,&tv)<=0)continue;
            Socket client{accept(listener.fd,nullptr,nullptr)};
            if(client.fd==INVALID_SOCKET)continue;
            DWORD timeout=700;
            setsockopt(client.fd,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<char*>(&timeout),sizeof(timeout));
            setsockopt(client.fd,SOL_SOCKET,SO_SNDTIMEO,reinterpret_cast<char*>(&timeout),sizeof(timeout));
            try {handle(client.fd,stop);} catch(...) { /* Close malformed or abandoned requests. */ }
        }
    }
    void handle(SOCKET s,std::stop_token stop) {
        std::string data;
        auto deadline=GetTickCount64()+1500;
        while(data.find("\r\n\r\n")==std::string::npos) {
            if(stop.stop_requested() || GetTickCount64()>deadline || data.size()>=8192)return;
            char buf[2048];
            int n=recv(s,buf,sizeof(buf),0);
            if(n<=0)return;
            data.append(buf,n);
        }
        // Only the authenticated workbench endpoint accepts bounded JSON bodies.
        const auto end=data.find("\r\n\r\n")+4;
        if(end>8192 || data.find('\0')!=data.npos)
            return respond(s,400);
        std::string_view lines(data.data(),end);
        auto cut=[&] {
            auto n=lines.find("\r\n");auto row=lines.substr(0,n);lines.remove_prefix(n+2);return row;
        };
        auto first=cut();
        if(!first.ends_with(" HTTP/1.1"))return respond(s,400);
        first.remove_suffix(9);
        const bool get=first.starts_with("GET ");
        if(!get && !first.starts_with("POST "))return respond(s,405);
        auto path=first.substr(get?4:5);
        std::map<std::string,std::string_view> headers;
        for(auto row=cut();!row.empty();row=cut()) {
            auto i=row.find(':');
            if(i==0 || i==row.npos)return respond(s,400);
            std::string key(row.substr(0,i));
            for(auto& ch:key){
                if(ch<=' ' || ch>=127)return respond(s,400);
                if(ch>='A' && ch<='Z')ch=char(ch+32);
            }
            row.remove_prefix(i+1);
            while(!row.empty() && (row.front()==' ' || row.front()=='\t'))row.remove_prefix(1);
            if(!headers.emplace(std::move(key),row).second)return respond(s,400);
        }
        if(headers["host"]!=authority || headers.contains("transfer-encoding"))return respond(s,400);
        const bool work=path=="/api/desk" && !get;
        if(!work && (end!=data.size() || (headers.contains("content-length") && headers["content-length"]!="0")))return respond(s,400);
        if(get) {
            if(path=="/")return respond(s,200,resource(IDR_HTML),"text/html; charset=utf-8");
            if(path=="/ui.css")return respond(s,200,resource(IDR_CSS),"text/css; charset=utf-8");
            if(path=="/assembly.html")return respond(s,200,resource(IDR_KIT0),"text/html; charset=utf-8");
            if(path=="/assembly.css")return respond(s,200,resource(IDR_KIT1),"text/css; charset=utf-8");
            if(path=="/assembly.js")return respond(s,200,resource(IDR_KIT2),"text/javascript; charset=utf-8");
            if(path=="/boards.js")return respond(s,200,resource(IDR_KIT3),"text/javascript; charset=utf-8");
            if(path=="/model.js")return respond(s,200,resource(IDR_KIT4),"text/javascript; charset=utf-8");
            if(path=="/viewer.js")return respond(s,200,resource(IDR_KIT5),"text/javascript; charset=utf-8");
            if(path=="/desk.js")return respond(s,200,resource(IDR_DESK),"text/javascript; charset=utf-8");
            if(path=="/desk.css")return respond(s,200,resource(IDR_STYLE),"text/css; charset=utf-8");
            if(path=="/app.js")return respond(s,200,resource(IDR_JS),"text/javascript; charset=utf-8");
            if(path=="/robot-mark.png")return respond(s,200,resource(IDR_MARK),"image/png");
            if(path=="/robot.png")return respond(s,200,resource(IDR_ROBOT),"image/png");
        }
        if(headers["x-robot-session"]!=token ||
           ((!get || headers.contains("origin")) && headers["origin"]!="http://"+authority))
            return respond(s,403);
        if(work) {
            auto length=headers["content-length"];size_t size{};
            if(length.empty()||headers["content-type"]!="application/json")return respond(s,400);
            auto [ptr,err]=std::from_chars(length.data(),length.data()+length.size(),size);
            if(err!=std::errc{} || ptr!=length.data()+length.size() || !size || size>430000 || data.size()-end>size)
                return respond(s,400);
            std::string body=data.substr(end);
            while(body.size()<size){
                if(GetTickCount64()>deadline||stop.stop_requested())return;
                char buf[8192];int n=recv(s,buf,int(std::min(sizeof buf,size-body.size())),0);
                if(n<=0)return;
                body.append(buf,n);
            }
            DWORD_PTR ready=0;
            if(stop.stop_requested()||!SendMessageTimeoutW(owner,request,WPARAM(Call::State),0,
               SMTO_ABORTIFHUNG|SMTO_BLOCK,1100,&ready)||ready!=200||stop.stop_requested())return respond(s,503);
            bool edit=false;
            {std::scoped_lock lock(mutex);edit=state.editing;}
            int status=400;auto out=desk::hub().web(body,edit,status);
            wipe(body);respond(s,status,out,"application/json; charset=utf-8");return;
        }
        auto it=std::find(std::begin(routes),std::end(routes),path);
        if(it==std::end(routes))return respond(s,404);
        auto call=Call(it-routes);
        if(get!=(call==Call::State))return respond(s,405);
        DWORD_PTR result=0;
        if(stop.stop_requested() || !SendMessageTimeoutW(owner,request,WPARAM(call),0,
            SMTO_ABORTIFHUNG|SMTO_BLOCK,1100,&result) || !result)return respond(s,503);
        if(result!=200)return respond(s,int(result));
        State snapshot;
        {std::scoped_lock lock(mutex);snapshot=state;}
        respond(s,200,encode(snapshot),"application/json; charset=utf-8");
    }
};
Server::Server()=default;
Server::~Server()=default;
std::wstring Server::start(HWND owner) {
    if(!impl_)impl_=std::make_unique<Impl>(owner);
    return wide("http://"+impl_->authority+"/#"+impl_->token);
}
void Server::publish(State state) {
    if(!impl_)return;
    std::scoped_lock lock(impl_->mutex);impl_->state=std::move(state);
}
void Server::close(){impl_.reset();desk::hub().close_web();}
}
