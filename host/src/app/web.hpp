#pragma once
#include "desktop/store.hpp"
#include <memory>

namespace robot::web {
constexpr UINT request=WM_APP+72;
enum class Call : unsigned { State, Home, Office, Meeting, Enable, Mute, Test,
                             Native, Connect, Speech, Local, Count };
struct State {
    Mode mode{};
    bool office{}, tts{}, asr{}, synthesis{}, questions{}, calendar{}, weather{}, owner{}, paired{};
    bool editing{}, localAsr{};
    unsigned used{}, limit{};
    std::string link;
};
class Server {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    Server();
    ~Server();
    std::wstring start(HWND owner);
    bool running() const {return bool(impl_);}
    void close();
    void publish(State state);
};
}
