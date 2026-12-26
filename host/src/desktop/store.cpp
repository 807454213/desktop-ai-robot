#include "desktop/store.hpp"
#include <wincrypt.h>
#include <sqlite3.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <cstring>
#include <algorithm>

namespace robot::desktop {
namespace {
using Json=nlohmann::json;
class Statement {
    sqlite3_stmt* stmt_{};
    void check(int code) { if(code!=SQLITE_OK) throw std::runtime_error("SQLite prepare/bind failed"); }
public:
    Statement(sqlite3* db,const char* sql) { check(sqlite3_prepare_v2(db,sql,-1,&stmt_,nullptr)); }
    ~Statement() {sqlite3_finalize(stmt_);}
    Statement(const Statement&)=delete;
    void bind(int scope,const char* key) {
        check(sqlite3_bind_int(stmt_,1,scope));
        check(sqlite3_bind_text(stmt_,2,key,-1,SQLITE_TRANSIENT));
    }
    void data(wire::View b) { check(sqlite3_bind_blob(stmt_,3,b.data(),int(b.size()),SQLITE_TRANSIENT)); }
    bool step() {
        int r=sqlite3_step(stmt_);
        if(r!=SQLITE_DONE && r!=SQLITE_ROW) throw std::runtime_error("SQLite step failed");
        return r==SQLITE_ROW;
    }
    wire::Bytes bytes() const {
        auto p=static_cast<const uint8_t*>(sqlite3_column_blob(stmt_,0));
        int n=sqlite3_column_bytes(stmt_,0);
        return !p || n<=0 ? wire::Bytes{} : wire::Bytes(p,p+n);
    }
};
struct LocalBlob {
    DATA_BLOB b{};
    ~LocalBlob() { if(b.pbData) { SecureZeroMemory(b.pbData,b.cbData); LocalFree(b.pbData); } }
};
wire::Bytes dpapi(wire::View bytes,int scope,const char* name,bool encrypt) {
    if(bytes.empty() || bytes.size()>65536) throw std::invalid_argument("invalid secret size");
    std::string extra="RobotHost.v1."+std::to_string(scope)+"."+name;
    DATA_BLOB input{DWORD(bytes.size()),const_cast<BYTE*>(bytes.data())};
    DATA_BLOB tag{DWORD(extra.size()),reinterpret_cast<BYTE*>(extra.data())};
    LocalBlob result;
    BOOL ok=encrypt ? CryptProtectData(&input,L"RobotHost",&tag,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&result.b)
        : CryptUnprotectData(&input,nullptr,&tag,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&result.b);
    if(!ok) throw std::runtime_error("DPAPI failure");
    return {result.b.pbData,result.b.pbData+result.b.cbData};
}
}
bool valid_workspace(std::string_view id) {
    if(id.empty()) return true; // Beijing DashScope shared endpoint
    if(id.size()>63 || id.front()=='-' || id.back()=='-' || id=="trial") return false;
    return std::all_of(id.begin(),id.end(),[](char c) {
        return (c>='a' && c<='z') || (c>='0' && c<='9') || c=='-';
    });
}
Store::Store(fs::path root):dir_(std::move(root)) {
    fs::create_directories(dir_);
    auto name=narrow((dir_/L"memory.db").native());
    if(sqlite3_open_v2(name.c_str(),&db_,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_FULLMUTEX,nullptr)!=SQLITE_OK) {
        sqlite3_close(db_); db_=nullptr; throw std::runtime_error("cannot open memory.db");
    }
    try {
        sqlite3_busy_timeout(db_,1000);
        sqlite3_limit(db_,SQLITE_LIMIT_LENGTH,131072);
        exec("PRAGMA page_size=4096; PRAGMA max_page_count=2048; PRAGMA journal_mode=DELETE;"
             "PRAGMA trusted_schema=OFF; PRAGMA secure_delete=ON; PRAGMA temp_store=MEMORY;"
             "CREATE TABLE IF NOT EXISTS pref(scope INTEGER,k TEXT,v BLOB NOT NULL,PRIMARY KEY(scope,k)) WITHOUT ROWID;");
    } catch(...) { sqlite3_close(db_); db_=nullptr; throw; }
}
Store::~Store() {sqlite3_close(db_);}
void Store::exec(const char* sql) const {
    if(sqlite3_exec(db_,sql,nullptr,nullptr,nullptr)!=SQLITE_OK) throw std::runtime_error("SQLite transaction failed");
}
wire::Bytes Store::get(int scope,const char* key) const {
    std::scoped_lock lock(mutex_);
    Statement stmt(db_,"SELECT v FROM pref WHERE scope=? AND k=?");
    stmt.bind(scope,key);
    return stmt.step()?stmt.bytes():wire::Bytes{};
}
bool Store::has(int scope,const char* key) const { return !get(scope,key).empty(); }
void Store::put(int scope,const char* key,wire::View data) {
    std::scoped_lock lock(mutex_);
    Statement stmt(db_,"INSERT OR REPLACE INTO pref(scope,k,v) VALUES(?,?,?)");
    stmt.bind(scope,key); stmt.data(data); stmt.step();
}
void Store::erase(int scope,const char* key) {
    std::scoped_lock lock(mutex_);
    Statement stmt(db_,"DELETE FROM pref WHERE scope=? AND k=?");
    stmt.bind(scope,key); stmt.step();
}
void Store::seal(int scope,const char* key,wire::View data) { put(scope,key,dpapi(data,scope,key,true)); }
wire::Bytes Store::unseal(int scope,const char* key) const {
    auto b=get(scope,key);
    return b.empty()?wire::Bytes{}:dpapi(b,scope,key,false);
}
std::optional<vision::Embedding> Store::owner(int scope) const {
    auto bytes=unseal(scope,"owner");
    if(bytes.empty()) return {};
    if(bytes.size()!=sizeof(vision::Embedding)) throw std::runtime_error("bad owner data");
    vision::Embedding result{};
    std::memcpy(result.data(),bytes.data(),bytes.size());
    SecureZeroMemory(bytes.data(),bytes.size()); return result;
}
void Store::save_owner(int scope,const vision::Embedding& v) {
    seal(scope,"owner",{reinterpret_cast<const uint8_t*>(v.data()),sizeof(v)});
}
Settings Store::settings(std::optional<Mode> chosen) const {
    std::scoped_lock lock(mutex_);
    Settings c;
    auto m=get(0,"mode");
    if(m.size()==2 && m[0]<=2) { c.mode=Mode(m[0]); c.office_profile=m[1]!=0; }
    if(chosen) c.mode=*chosen;
    if(c.mode!=Mode::Meeting) c.office_profile=c.mode==Mode::Office;
    auto data=get(c.scope(),"prefs");
    if(data.empty()) return c;
    auto prefs=Json::parse(data);
    c.com=prefs.value("com",0);
    c.ip=prefs.value("ip","");
    c.port=prefs.value<uint16_t>("port",7401);
    // An older build spoke through the Windows output (possibly a headset).
    // That consent must never turn on a speaker in the room after an upgrade.
    c.tts=!c.office_profile && prefs.value("device_tts",false);
    c.calendar=wide(prefs.value("ics",""));
    c.weather_url=wide(prefs.value("weather",""));
    c.cloud.enabled=prefs.value("cloud",false);
    c.cloud.endpoint=wide(prefs.value("endpoint",""));
    c.cloud.model=prefs.value("model","");
    c.cloud.monthly_cents=prefs.value("cap",0u);
    c.cloud.per_request_cents=prefs.value("reserve",0u);
    // Never migrate permission from local speech, room playback or the text API.
    c.speech.recognize=prefs.value("cloud_asr",false);
    c.speech.synthesize=!c.office_profile && prefs.value("cloud_tts",false);
    c.speech.workspace=prefs.value("voice_workspace","");
    c.speech.monthly_requests=prefs.value("voice_calls",100u);
    return c;
}
void Store::save(const Settings& c,std::optional<std::string_view> api_key,
                 std::optional<std::string_view> speech_key) {
    std::scoped_lock lock(mutex_);
    Json prefs={{"com",c.com},{"ip",c.ip},{"port",c.port},{"device_tts",c.tts && !c.office_profile},
        {"ics",narrow(c.calendar.native())},{"weather",narrow(c.weather_url)},{"cloud",c.cloud.enabled},
        {"endpoint",narrow(c.cloud.endpoint)},{"model",c.cloud.model},
        {"cap",c.cloud.monthly_cents},{"reserve",c.cloud.per_request_cents},
        {"cloud_asr",c.speech.recognize},{"cloud_tts",c.speech.synthesize && !c.office_profile},
        {"voice_workspace",c.speech.workspace},{"voice_calls",c.speech.monthly_requests}};
    if(!valid_workspace(c.speech.workspace) || c.speech.monthly_requests>1000000 ||
       (speech_key && (speech_key->size()>1024 || std::any_of(speech_key->begin(),speech_key->end(),
            [](unsigned char ch){return ch<33 || ch>126;}))))
        throw std::invalid_argument("invalid speech settings");
    const auto previous=get(c.scope(),"prefs");
    if(!previous.empty()) {
        const auto old=Json::parse(previous);
        if(!speech_key && has(c.scope(),"speech.api") && c.speech.workspace!=old.value("voice_workspace",""))
            throw std::invalid_argument("voice key must be rebound");
        if(old.contains("tts") && old["tts"].is_boolean()) prefs["tts"]=old["tts"];
    }
    auto text=prefs.dump();
    exec("BEGIN IMMEDIATE");
    try {
        if(api_key) {
            if(api_key->empty()) erase(c.scope(),"api");
            else seal(c.scope(),"api",{reinterpret_cast<const uint8_t*>(api_key->data()),api_key->size()});
        }
        if(speech_key) {
            if(speech_key->empty()) erase(c.scope(),"speech.api");
            else seal(c.scope(),"speech.api",{reinterpret_cast<const uint8_t*>(speech_key->data()),speech_key->size()});
        }
        put(c.scope(),"prefs",{reinterpret_cast<const uint8_t*>(text.data()),text.size()});
        // Only set_mode may change the live scene. A dialog can outlive a voice mute.
        exec("COMMIT");
    } catch(...) {exec("ROLLBACK"); throw;}
}
void Store::set_mode(Mode mode) {
    std::scoped_lock lock(mutex_);
    auto c=settings(mode);
    put(0,"mode",wire::Bytes{uint8_t(mode),uint8_t(c.office_profile)});
}
bool Store::reserve(unsigned month,unsigned cap,unsigned amount) {
    if(!cap || !amount || amount>cap) return false;
    std::scoped_lock lock(mutex_);
    auto b=get(0,"cloud-budget");
    uint32_t used=0;
    if(!b.empty()) {
        if(b.size()!=8 || month<wire::le32(b,0)) return false;
        if(month==wire::le32(b,0)) used=wire::le32(b,4);
    }
    if(used>cap-amount) return false;
    b.resize(8); wire::put32(b,0,month); wire::put32(b,4,used+amount);
    put(0,"cloud-budget",b); return true;
}
namespace {
unsigned current_month() {
    SYSTEMTIME t{};GetLocalTime(&t);return t.wYear*100u+t.wMonth;
}
unsigned used_calls(wire::View b,unsigned month) {
    if(b.empty()) return 0;
    if(b.size()!=8 || month<wire::le32(b,0)) return UINT_MAX;
    return month==wire::le32(b,0)?wire::le32(b,4):0;
}
}
unsigned Store::speech_used(int scope) const {
    return used_calls(get(scope,"speech.calls"),current_month());
}
Store::SpeechPermit Store::claim_speech(const Settings& expected,bool synthesis,std::string& token) {
    wipe(token);
    std::scoped_lock lock(mutex_);
    // Recheck persisted permissions before dispatch if the tray just changed profiles.
    const auto live=settings();
    const auto& config=live.speech;
    if(live.mode==Mode::Meeting || live.scope()!=expected.scope() || live.mode!=expected.mode ||
       config!=expected.speech || !valid_workspace(config.workspace) || config.monthly_requests>1000000 ||
       (synthesis ? (!config.synthesize || !live.tts || live.mode!=Mode::Home) : !config.recognize))
        return SpeechPermit::Disabled;
    auto secret=unseal(live.scope(),"speech.api");
    struct Erase { wire::Bytes& b; ~Erase(){if(!b.empty()) SecureZeroMemory(b.data(),b.size());} } erase_key{secret};
    if(secret.empty() || secret.size()>1024 ||
       std::any_of(secret.begin(),secret.end(),[](uint8_t ch){return ch<33 || ch>126;}))
        return SpeechPermit::KeyMissing;
    // A second logon session can share this Windows account's data directory.
    // Serialize read/check/increment in SQLite as well as on this process's mutex.
    exec("BEGIN IMMEDIATE");
    try {
        const auto month=current_month(),used=used_calls(get(live.scope(),"speech.calls"),month);
        if(used>=config.monthly_requests) {exec("ROLLBACK");return SpeechPermit::Quota;}
        wire::Bytes bytes(8);wire::put32(bytes,0,month);wire::put32(bytes,4,used+1);
        put(live.scope(),"speech.calls",bytes);
        exec("COMMIT");
    } catch(...) {exec("ROLLBACK");throw;}
    token.assign(secret.begin(),secret.end());
    return SpeechPermit::Granted;
}
void Store::log(std::string_view event) noexcept {
    try {
        std::scoped_lock lock(mutex_);
        auto p=dir_/L"runtime.log";
        if(fs::exists(p) && fs::file_size(p)>=256*1024) {
            if(!MoveFileExW(p.c_str(),(dir_/L"runtime.prev.log").c_str(),MOVEFILE_REPLACE_EXISTING)) return;
        }
        std::ofstream(p,std::ios::app)<<now_ms()<<" "<<event.substr(0,150)<<'\n';
    } catch(...) {}
}
}
