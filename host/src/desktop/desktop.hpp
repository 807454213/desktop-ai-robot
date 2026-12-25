#pragma once
#include "app/platform.hpp"
#include <ctime>
#include <optional>

namespace robot::desktop {
struct Appointment {
    std::time_t start;
    std::string title;
    bool all_day;
};
std::vector<Appointment> parse_ics(std::string_view bytes);
std::vector<Appointment> read_calendar(const fs::path& file);
std::string next_appointment(const std::vector<Appointment>& events, std::time_t now);

struct SystemStatus { uint8_t cpu, memory; };
class Monitor {
    uint64_t idle_{}, total_{};
    Millis due_{};
public:
    std::optional<SystemStatus> poll(bool visible, Millis now);
};
}
