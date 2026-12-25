#include "desktop/http.hpp"

namespace robot::desktop {
std::unique_ptr<VoiceExchange> post_voice(VoicePost& request) {
    auto http=std::make_unique<Http>();
    if(!http->speech(request)) return {};
    return http;
}
}
