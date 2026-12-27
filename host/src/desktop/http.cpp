#include "desktop/http_io.hpp"
#include "audio/cloud.hpp"
#include <nlohmann/json.hpp>
#include <cmath>

namespace robot::desktop {
namespace {
using Json=nlohmann::json;
struct Address { std::wstring host,path; INTERNET_PORT port{}; };
std::optional<Address> parse_url(const std::wstring& url) {
    if(url.empty() || url.size()>2048 || url.find_first_of(L"\r\n\t #\\")!=url.npos ||
       url.find(L'\0')!=url.npos) return {};
    URL_COMPONENTS c{};
    c.dwStructSize=sizeof(c);
    c.dwSchemeLength=c.dwHostNameLength=c.dwUserNameLength=c.dwPasswordLength=DWORD(-1);
    c.dwUrlPathLength=c.dwExtraInfoLength=DWORD(-1);
    if(!WinHttpCrackUrl(url.c_str(),DWORD(url.size()),0,&c) || c.nScheme!=INTERNET_SCHEME_HTTPS ||
       !c.dwHostNameLength || c.dwUserNameLength || c.dwPasswordLength || !c.nPort) return {};
    Address addr;
    addr.host.assign(c.lpszHostName,c.dwHostNameLength);
    if(c.dwUrlPathLength) addr.path.assign(c.lpszUrlPath,c.dwUrlPathLength);
    else addr.path=L"/";
    if(c.dwExtraInfoLength) addr.path.append(c.lpszExtraInfo,c.dwExtraInfoLength);
    addr.port=c.nPort; return addr;
}
void checked(BOOL value) {
    if(!value) throw std::runtime_error("WinHTTP failed");
}
}
bool safe_url(const std::wstring& url) {return parse_url(url).has_value();}
std::string short_answer(const std::string& body) {
    try {
        auto json=Json::parse(body);
        auto s=json.at("choices").at(0).at("message").at("content").get<std::string>();
        std::erase_if(s,[](char c){return uint8_t(c)<32;});
        if(s.empty()) return {};
        auto p=wire::text(wire::Op::Text,s);
        return {p.begin()+1,p.end()};
    } catch(...) {return {};}
}
std::string temperature(const std::string& body) {
    try {
        auto json=Json::parse(body);
        double c=json.at("current").at("temperature_2m").get<double>();
        if(!std::isfinite(c) || c<-100 || c>80) return {};
        return std::to_string(int(std::lround(c)))+" °C";
    } catch(...) {return {};}
}
namespace detail {
Transfer::~Transfer() { wipe(body); wipe(response); SecureZeroMemory(buffer.data(),buffer.size()); }
void Transfer::release() {if(refs.fetch_sub(1)==1) delete this;}
void CALLBACK Transfer::callback(HINTERNET,DWORD_PTR ctx,DWORD event,void*,DWORD n) noexcept {
    auto self=reinterpret_cast<Transfer*>(ctx);
    if(!self) return;
    switch(event) {
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING: self->release(); return;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE: self->count=n; break;
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR: break;
    default:return;
    }
    self->status.store(event,std::memory_order_release);
}
void Transfer::send(std::string&& payload,std::string& token) {
    deadline=now_ms()+(kind==Kind::SpeechSse?12000:8000);
    body=std::move(payload); post=!body.empty();
    DWORD disable=WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_AUTHENTICATION;
    checked(WinHttpSetOption(req,WINHTTP_OPTION_DISABLE_FEATURE,&disable,sizeof(disable)));
    auto ctx=reinterpret_cast<DWORD_PTR>(this);
    checked(WinHttpSetOption(req,WINHTTP_OPTION_CONTEXT_VALUE,&ctx,sizeof(ctx)));
    auto events=WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS|WINHTTP_CALLBACK_FLAG_HANDLES;
    if(WinHttpSetStatusCallback(req,&Transfer::callback,events,0)==WINHTTP_INVALID_STATUS_CALLBACK)
        throw std::runtime_error("WinHTTP callback failed");
    ++refs; // second reference belongs to HANDLE_CLOSING, even after cancellation
    if(post) {
        std::wstring headers;
        headers.reserve(token.size()+200);
        if(kind==Kind::SpeechSse) headers+=L"X-DashScope-SSE: enable\r\nAccept: text/event-stream\r\n";
        headers+=L"Content-Type: application/json; charset=utf-8\r\nAuthorization: Bearer ";
        headers.append(token.begin(),token.end()); headers+=L"\r\n";
        auto ok=WinHttpAddRequestHeaders(req,headers.c_str(),DWORD(headers.size()),WINHTTP_ADDREQ_FLAG_ADD);
        SecureZeroMemory(headers.data(),headers.size()*sizeof(wchar_t)); checked(ok);
    }
    checked(WinHttpSendRequest(req,nullptr,0,post?body.data():nullptr,DWORD(body.size()),DWORD(body.size()),ctx));
}
std::optional<std::string> Transfer::advance(Millis now) {
    if(now>=deadline) return std::string{};
    auto state=status.exchange(0,std::memory_order_acquire);
    switch(state) {
    case 0: return {};
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        checked(WinHttpReceiveResponse(req,nullptr)); return {};
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE: {
        DWORD code{},size=sizeof(code);
        checked(WinHttpQueryHeaders(req,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&code,&size,nullptr));
        if(code!=200) {
            if(code==401 || code==403) outcome=VoiceStatus::Key;
            if(code==429) outcome=VoiceStatus::Throttled;
            return std::string{};
        }
        if(kind!=Kind::Default) {
            wchar_t type[256]{};size=sizeof(type);
            checked(WinHttpQueryHeaders(req,WINHTTP_QUERY_CONTENT_TYPE,nullptr,type,&size,nullptr));
            std::wstring mime(type);
            if(auto semi=mime.find(L';');semi!=mime.npos) mime.resize(semi);
            while(!mime.empty() && (mime.back()==L' ' || mime.back()==L'\t')) mime.pop_back();
            if(_wcsicmp(mime.c_str(),kind==Kind::SpeechSse?L"text/event-stream":L"application/json")) {
                outcome=VoiceStatus::BadResponse; return std::string{};
            }
        }
        break;
    }
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        if(!count) {
            if(kind==Kind::Default) return post?short_answer(response):temperature(response);
            outcome=VoiceStatus::Ok;
            return std::move(response);
        }
        if(count>buffer.size() || response.size()+count>(kind==Kind::SpeechSse?audio::cloud::max_tts_body:65536)) {
            outcome=VoiceStatus::BadResponse;return std::string{};
        }
        response.append(buffer.data(),count); break;
    default: return std::string{};
    }
    checked(WinHttpReadData(req,buffer.data(),DWORD(buffer.size()),nullptr));
    return {};
}
void Transfer::close() noexcept {
    if(req) WinHttpCloseHandle(req);
    if(conn) WinHttpCloseHandle(conn);
    if(session) WinHttpCloseHandle(session);
    release();
}
}
namespace {
void open_https(detail::Transfer& transfer,const Address& a,bool post) {
    auto& session=transfer.session;
    auto& conn=transfer.conn;
    auto& req=transfer.req;
    auto direct=a.host==L"127.0.0.1" || a.host==L"localhost" || a.host==L"::1";
    session=WinHttpOpen(L"RobotHost/1",direct?WINHTTP_ACCESS_TYPE_NO_PROXY:WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                        nullptr,nullptr,WINHTTP_FLAG_ASYNC);
    checked(session!=nullptr);
    checked(WinHttpSetTimeouts(session,2000,2500,3000,6000));
    conn=WinHttpConnect(session,a.host.c_str(),a.port,0);
    checked(conn!=nullptr);
    req=WinHttpOpenRequest(conn,post?L"POST":L"GET",a.path.c_str(),nullptr,WINHTTP_NO_REFERER,
                           WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE|WINHTTP_FLAG_REFRESH);
    checked(req!=nullptr);
}
}
Http::~Http() { cancel(); }
void Http::cancel() {
    auto r=request_;
    if(!r) return;
    request_=nullptr;
    r->close();
}
bool Http::start(const std::wstring& url,std::string body,std::string token,Kind kind) {
    bool ok=false;
    try {
        auto addr=parse_url(url);
        if(addr && !active()) {
            request_=new detail::Transfer;
            request_->kind=kind;outcome_=VoiceStatus::Network;
            open_https(*request_,*addr,!body.empty());
            request_->send(std::move(body),token);
            ok=true;
        }
    } catch(...) { cancel(); }
    wipe(token);wipe(body); return ok;
}
std::string question_json(const Cloud& c,const std::string& text,const std::string& jpeg,
    const std::vector<std::pair<std::string,std::string>>& history){
    Json messages=Json::array();
    for(auto& [q,a]:history){
        messages.push_back({{"role","user"},{"content",q}});
        messages.push_back({{"role","assistant"},{"content",a}});
    }
    Json content=text;
    if(!jpeg.empty())content=Json::array({{{"type","text"},{"text",text}},
        {{"type","image_url"},{"image_url",{{"url","data:image/jpeg;base64,"+jpeg}}}}});
    messages.push_back({{"role","user"},{"content",std::move(content)}});
    Json payload={{"model",c.model},{"max_tokens",96},{"stream",false},{"messages",std::move(messages)}};
    return payload.dump();
}
bool Http::ask(Store& store,const Settings& prefs,const std::string& text,const std::string& jpeg,
               const std::vector<std::pair<std::string,std::string>>& history) try {
    const auto& c=prefs.cloud;
    if(active() || !c.enabled || !safe_url(c.endpoint) || c.model.empty() || c.model.size()>128 ||
       text.empty() || text.size()>1024 || jpeg.size()>420000 || history.size()>3) return false;
    auto key=store.unseal(prefs.scope(),"api");
    if(key.empty()) return false;
    std::string token(key.begin(),key.end());
    SecureZeroMemory(key.data(),key.size());
    SYSTEMTIME now{};GetLocalTime(&now);
    if(std::any_of(token.begin(),token.end(),[](unsigned char ch){return ch<33 || ch>126;}) ||
       !store.reserve(100*now.wYear+now.wMonth,c.monthly_cents,c.per_request_cents)) {
        wipe(token);return false;
    }
    // Reserve the user-specified worst-case charge before dispatch, including
    // failures. The caller supplies only opted-in history or a reviewed still.
    return start(c.endpoint,question_json(c,text,jpeg,history),std::move(token));
} catch(const std::exception&) {
    // A locked credential vault or an invalid provider configuration must
    // leave the local command path usable and must never trigger a retry.
    return false;
}
bool Http::speech(VoicePost& r) {
    if(r.body.empty() || r.body.size()>700000 || r.token.empty() || r.token.size()>1024 ||
       std::any_of(r.token.begin(),r.token.end(),[](unsigned char c){return c<33 || c>126;})) return false;
    return start(r.url,std::move(r.body),std::move(r.token),r.synthesis?Kind::SpeechSse:Kind::SpeechJson);
}
bool Http::weather(const std::wstring& url) { return !url.empty() && start(url,{},{}); }
std::optional<std::string> Http::poll(Millis now) {
    if(!active()) return {};
    std::optional<std::string> result;
    try { result=request_->advance(now); } catch(...) { result=std::string{}; }
    if(result) {outcome_=request_->outcome;cancel();}
    return result;
}
}
