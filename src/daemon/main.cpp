#include <cstring>
#include <print>

#include "daemon.hpp"

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--version") == 0) {
            std::println("pomod {}", POMO_VERSION);
            return 0;
        }
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            std::println("pomod {} - pomodoro daemon for Hyprland/Waybar\n\n"
                         "Runs in the foreground; start it from hyprland.conf:  exec-once = pomod\n"
                         "Control it with the `pomo` command. Config: ~/.config/pomo/config.ini",
                         POMO_VERSION);
            return 0;
        }
    }
    pomo::Daemon daemon;
    return daemon.run();
}
