#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <vector>

#include "config.hpp"

namespace pomo {

// Starts a detached child in its own session with a clean signal mask.
// extra_env entries are "KEY=VALUE" and override the inherited environment.
pid_t spawn_process(const std::vector<std::string>& argv, const std::vector<std::string>& extra_env = {});
void reap_children();  // call on SIGCHLD
std::optional<fs::path> find_executable(std::string_view name);

class SoundPlayer {
public:
    void configure(const Config& cfg);
    void play(std::string_view event, bool force = false);

private:
    Config cfg_;
    std::optional<fs::path> pw_play_, paplay_;
    bool probed_ = false;
    bool warned_no_player_ = false;
    pid_t last_ = -1;
};

// Sends one request to Hyprland's IPC socket. nullopt when Hyprland is not reachable.
std::optional<std::string> hypr_request(const std::string& request);

}  // namespace pomo
