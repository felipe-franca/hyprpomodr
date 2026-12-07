#pragma once

#include <sdbus-c++/sdbus-c++.h>

#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "config.hpp"
#include "effects.hpp"
#include "notifier.hpp"
#include "pomodoro.hpp"
#include "stats.hpp"
#include "tray.hpp"

namespace pomo {

// Single-threaded daemon: one poll() loop over D-Bus, signals, a timerfd,
// inotify (config reload) and the control socket.
class Daemon {
public:
    Daemon();
    ~Daemon();
    int run();

private:
    struct Client {
        int fd;
        std::string in{};
        bool subscriber = false;
    };

    bool setup();
    bool listen_socket();
    void reload_config();
    void restore_state();
    void save_state(bool force);

    void handle_signals();
    void handle_inotify();
    void accept_clients();
    bool read_client(Client& c);  // false = close it
    void broadcast(const std::string& line);

    std::string execute(const std::string& line, Client* client);
    bool process_events();
    void on_start(const Event& e);
    void on_end(const Event& e);
    void run_hook(const std::string& name, const Event& e);
    void notify_end(const Event& e);

    void refresh();
    void refresh_today(bool force);
    void arm_timer();

    std::string describe(bool precise) const;
    std::string waybar_json() const;
    std::string status_json() const;
    TrayView tray_view() const;

    Config cfg_;
    Pomodoro timer_;
    SoundPlayer sound_;

    std::unique_ptr<sdbus::IConnection> bus_;
    std::unique_ptr<Tray> tray_;
    std::unique_ptr<Notifier> notifier_;

    int signal_fd_ = -1;
    int timer_fd_ = -1;
    int inotify_fd_ = -1;
    int listen_fd_ = -1;
    std::vector<Client> clients_;
    std::vector<std::string> pending_;  // commands queued from D-Bus callbacks

    std::string last_waybar_;
    DayTotals today_;
    int today_key_ = 0;
    bool running_ = true;
    std::chrono::steady_clock::time_point last_save_{};
};

}  // namespace pomo
