#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "protocol/transport.hpp"
#include <algorithm>

namespace robot::wire {
Winsock::Winsock() { WSADATA d{}; if(WSAStartup(MAKEWORD(2,2),&d)) throw Error("Winsock init"); }
Winsock::~Winsock() { WSACleanup(); }
bool valid_ipv4(const std::string& ip) {
    IN_ADDR a{};
    return !ip.empty() && InetPtonA(AF_INET,ip.c_str(),&a)==1 &&
           a.S_un.S_un_b.s_b1!=0 && a.S_un.S_un_b.s_b1<224;
}
namespace {
class Socket final : public Stream {
    SOCKET s_;
    static int result(int rc) noexcept {
        if(rc>0) return rc;
        if(rc==SOCKET_ERROR && WSAGetLastError()==WSAEWOULDBLOCK) return 0;
        return -1;
    }
public:
    explicit Socket(SOCKET s):s_(s){}
    ~Socket() override {closesocket(s_);}
    Kind kind() const override {return Kind::Tcp;}
    int read(uint8_t* dst,size_t n) noexcept override {
        return result(recv(s_,reinterpret_cast<char*>(dst),int(n),0));
    }
    int write(const uint8_t* src,size_t n) noexcept override {
        return result(send(s_,reinterpret_cast<const char*>(src),int(n),0));
    }
};
class Serial final : public Stream {
    HANDLE handle_,event_;
    int transfer(bool writing,void* ptr,size_t n) noexcept {
        OVERLAPPED ov{};
        ov.hEvent=event_; ResetEvent(event_);
        DWORD bytes=0;
        BOOL ok=writing?WriteFile(handle_,ptr,DWORD(n),&bytes,&ov)
                       :ReadFile(handle_,ptr,DWORD(n),&bytes,&ov);
        if(!ok) {
            if(GetLastError()!=ERROR_IO_PENDING) return -1;
            if(!GetOverlappedResultEx(handle_,&ov,&bytes,writing?60:8,FALSE)) {
                CancelIoEx(handle_,&ov);
                GetOverlappedResult(handle_,&ov,&bytes,TRUE); // ov and buffer must outlive cancellation
                return -1;
            }
        }
        return int(bytes);
    }
public:
    explicit Serial(HANDLE h):handle_(h),event_(CreateEventW(nullptr,TRUE,FALSE,nullptr)) {}
    ~Serial() override { if(event_) CloseHandle(event_); CloseHandle(handle_); }
    bool configure() {
        DCB state{}; state.DCBlength=sizeof(state);
        if(!event_ || !GetCommState(handle_,&state)) return false;
        state.BaudRate=CBR_115200; state.ByteSize=8; state.Parity=NOPARITY; state.StopBits=ONESTOPBIT;
        state.fBinary=TRUE; state.fParity=FALSE;
        state.fDtrControl=DTR_CONTROL_DISABLE; state.fRtsControl=RTS_CONTROL_DISABLE;
        state.fOutxCtsFlow=state.fOutxDsrFlow=state.fInX=state.fOutX=state.fAbortOnError=FALSE;
        state.fDsrSensitivity=FALSE; state.fNull=state.fErrorChar=FALSE;
        COMMTIMEOUTS tm{MAXDWORD,0,0,0,50};
        SetupComm(handle_,256*1024,8192);
        return SetCommState(handle_,&state) && SetCommTimeouts(handle_,&tm)
            && PurgeComm(handle_,PURGE_RXCLEAR|PURGE_TXCLEAR);
    }
    Kind kind() const override {return Kind::Cdc;}
    int read(uint8_t* dst,size_t n) noexcept override {
        COMSTAT q{}; DWORD errors{};
        if(!ClearCommError(handle_,&errors,&q) || errors) return -1;
        if(!q.cbInQue) return 0;
        return transfer(false,dst,std::min<size_t>(n,q.cbInQue));
    }
    int write(const uint8_t* src,size_t n) noexcept override { return transfer(true,const_cast<uint8_t*>(src),n); }
};
}
std::unique_ptr<Stream> adopt_tcp(uintptr_t id) {
    if(id==INVALID_SOCKET) throw Error("invalid socket");
    auto sock=std::make_unique<Socket>(id);
    u_long one=1;
    if(ioctlsocket(id,FIONBIO,&one)!=0) throw Error("nonblocking TCP failed");
    setsockopt(id,IPPROTO_TCP,TCP_NODELAY,reinterpret_cast<const char*>(&one),sizeof(one));
    return sock;
}
std::unique_ptr<Stream> connect_tcp(const std::string& ip,uint16_t port,unsigned timeout_ms) {
    if(!valid_ipv4(ip) || !port) throw Error("invalid TCP address");
    sockaddr_in addr{};
    addr.sin_family=AF_INET; addr.sin_port=htons(port); InetPtonA(AF_INET,ip.c_str(),&addr.sin_addr);
    SOCKET s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    auto sock=adopt_tcp(s);
    if(connect(s,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==0) return sock;
    if(WSAGetLastError()!=WSAEWOULDBLOCK) throw Error("TCP connect failed");
    WSAPOLLFD f{s,POLLWRNORM,0};
    int err=0,len=sizeof(err);
    if(WSAPoll(&f,1,int(timeout_ms))<=0 || !(f.revents&POLLWRNORM) ||
       getsockopt(s,SOL_SOCKET,SO_ERROR,reinterpret_cast<char*>(&err),&len)!=0 || err)
        throw Error("TCP connection unavailable");
    return sock;
}
std::unique_ptr<Stream> open_cdc(int com) {
    if(com<=0 || com>4096) throw Error("invalid COM number");
    std::wstring name=L"\\\\.\\COM"+std::to_wstring(com);
    auto h=CreateFileW(name.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
    if(h==INVALID_HANDLE_VALUE) throw Error("CDC unavailable");
    auto serial=std::make_unique<Serial>(h);
    if(!serial->configure()) throw Error("cannot configure CDC");
    return serial;
}
}
