#pragma once
#include "behavior/state.hpp"
#include "vision/vision.hpp"
#include <mutex>
#include <optional>

struct sqlite3;
namespace robot::desktop {
struct Cloud {
    bool enabled{};
    std::wstring endpoint;
    std::string model;
    unsigned monthly_cents{}, per_request_cents{};
};
struct Speech {
    bool recognize{}, synthesize{};
    std::string workspace; // optional Beijing workspace ID, never an arbitrary URL
    unsigned monthly_requests=100;
    bool operator==(const Speech&) const =default;
};
bool valid_workspace(std::string_view id);
struct Settings {
    Mode mode=Mode::Home;
    bool office_profile=false;
    int com=0;
    std::string ip;
    uint16_t port=7401;
    bool tts=false;
    fs::path calendar;
    std::wstring weather_url;
    Cloud cloud;
    Speech speech;
    int scope() const { return office_profile?2:1; }
};
class Store {
    sqlite3* db_{};
    fs::path dir_;
    mutable std::recursive_mutex mutex_;
    void exec(const char* sql) const;
    void put(int scope, const char* k, wire::View data);
    wire::Bytes get(int scope, const char* k) const;
public:
    explicit Store(fs::path root);
    ~Store();
    Store(const Store&)=delete;
    Settings settings(std::optional<Mode> mode={}) const;
    void save(const Settings& settings,std::optional<std::string_view> api_key={},
              std::optional<std::string_view> speech_key={});
    void set_mode(Mode mode);
    void seal(int scope,const char* key,wire::View data);
    wire::Bytes unseal(int scope,const char* key) const;
    void erase(int scope,const char* key);
    bool has(int scope,const char* key) const;
    void save_owner(int scope,const vision::Embedding& value);
    std::optional<vision::Embedding> owner(int scope) const;
    bool reserve(unsigned month,unsigned cap,unsigned amount);
    // Per-profile call limit, separate from the text LLM budget. Never retry a failed call.
    unsigned speech_used(int scope) const;
    enum class SpeechPermit { Granted, Disabled, Quota, KeyMissing };
    SpeechPermit claim_speech(const Settings&,bool synthesis,std::string& token);
    void log(std::string_view event) noexcept; // lifecycle events only, never user content
};
}
