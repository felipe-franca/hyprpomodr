#include "daemon.hpp"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <ctime>
#include <format>
#include <fstream>
#include <poll.h>
#include <print>
#include <sstream>
#include <sys/inotify.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <unistd.h>

namespace pomo {

namespace {

constexpr uint32_t kColorFocus = 0xE5534B;
constexpr uint32_t kColorShortBreak = 0x57AB5A;
constexpr uint32_t kColorLongBreak = 0x539BF5;
constexpr uint32_t kColorPaused = 0x8B949E;

const char* emoji(Phase p) {
    switch (p) {
        case Phase::Focus: return "🍅";
        case Phase::ShortBreak: return "☕";
        case Phase::LongBreak: return "🌴";
    }
    return "";
}

uint32_t phase_color(Phase p) {
    switch (p) {
        case Phase::Focus: return kColorFocus;
        case Phase::ShortBreak: return kColorShortBreak;
        case Phase::LongBreak: return kColorLongBreak;
    }
    return kColorFocus;
}

std::string clock_in(int64_t ms_from_now) {
    const std::time_t t = std::time(nullptr) + static_cast<std::time_t>((ms_from_now + 999) / 1000);
    std::tm tm{};
    localtime_r(&t, &tm);
    return std::format("{:02}:{:02}", tm.tm_hour, tm.tm_min);
}

int64_t ceil_minute(int64_t ms) { return (ms + 59'999) / 60'000 * 60'000; }

bool send_line(int fd, const std::string& line) {
    const std::string data = line + "\n";
    size_t off = 0;
    while (off < data.size()) {
        const ssize_t n = send(fd, data.data() + off, data.size() - off, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n > 0) off += static_cast<size_t>(n);
        else if (n < 0 && errno == EINTR) continue;
        else return false;
    }
    return true;
}

}  // namespace

Daemon::Daemon() : timer_(cfg_) {}

Daemon::~Daemon() {
    for (auto& c : clients_) close(c.fd);
    for (int fd : {signal_fd_, timer_fd_, inotify_fd_}) if (fd >= 0) close(fd);
    if (listen_fd_ >= 0) {
        close(listen_fd_);
        unlink(socket_path().c_str());
    }
}

// ---------------------------------------------------------------- setup

bool Daemon::setup() {
    sigset_t mask;
    sigemptyset(&mask);
    for (int sig : {SIGINT, SIGTERM, SIGHUP, SIGCHLD}) sigaddset(&mask, sig);
    sigprocmask(SIG_BLOCK, &mask, nullptr);
    std::signal(SIGPIPE, SIG_IGN);
    signal_fd_ = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    timer_fd_ = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (signal_fd_ < 0 || timer_fd_ < 0) {
        std::println(stderr, "pomod: cannot create signalfd/timerfd: {}", std::strerror(errno));
        return false;
    }

    if (!listen_socket()) return false;

    std::error_code ec;
    for (const auto& dir : {config_dir(), state_dir(), data_dir()}) fs::create_directories(dir, ec);
    ensure_default_config(config_file());
    reload_config();
    restore_state();
    refresh_today(true);

    inotify_fd_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (inotify_fd_ >= 0) inotify_add_watch(inotify_fd_, config_dir().c_str(), IN_CLOSE_WRITE | IN_MOVED_TO);

    try {
        bus_ = sdbus::createSessionBusConnection();
        tray_ = std::make_unique<Tray>(*bus_, [this](const std::string& cmd) { pending_.push_back(cmd); });
        notifier_ = std::make_unique<Notifier>(*bus_, [this](const std::string& action) {
            if (action == "start") pending_.push_back("start");
        });
    } catch (const sdbus::Error& e) {
        std::println(stderr, "pomod: D-Bus unavailable ({}); tray and notifications disabled", e.getMessage());
        notifier_.reset();
        tray_.reset();
        bus_.reset();
    }
    return true;
}

bool Daemon::listen_socket() {
    const std::string path = socket_path().string();
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof(addr.sun_path)) {
        std::println(stderr, "pomod: socket path too long: {}", path);
        return false;
    }
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);

    // Single instance: if something answers on the socket, another pomod is running.
    if (int probe = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); probe >= 0) {
        const bool alive = connect(probe, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0;
        close(probe);
        if (alive) {
            std::println(stderr, "pomod: already running ({})", path);
            return false;
        }
    }
    unlink(path.c_str());

    listen_fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    const mode_t old = umask(0077);
    const bool ok = listen_fd_ >= 0 && bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0 &&
                    listen(listen_fd_, 16) == 0;
    umask(old);
    if (!ok) {
        std::println(stderr, "pomod: cannot listen on {}: {}", path, std::strerror(errno));
        return false;
    }
    return true;
}

void Daemon::reload_config() {
    std::vector<std::string> warnings;
    cfg_ = load_config(config_file(), &warnings);
    for (const auto& w : warnings) std::println(stderr, "pomod: {}", w);
    timer_.set_config(cfg_);
    sound_.configure(cfg_);
}

void Daemon::restore_state() {
    std::ifstream in(state_dir() / "state");
    if (!in) return;
    std::stringstream ss;
    ss << in.rdbuf();
    timer_.restore(ss.str());
}

void Daemon::save_state(bool force) {
    const auto now = std::chrono::steady_clock::now();
    if (!force && !(timer_.status() == Status::Running && now - last_save_ > std::chrono::seconds(30))) return;
    last_save_ = now;
    const fs::path path = state_dir() / "state";
    const fs::path tmp = path.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        out << timer_.serialize();
        if (!out) return;
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
}

// ---------------------------------------------------------------- loop

int Daemon::run() {
    if (!setup()) return 1;
    std::println(stderr, "pomod {}: listening on {}", POMO_VERSION, socket_path().string());

    refresh();
    arm_timer();

    std::vector<pollfd> fds;
    while (running_) {
        fds.clear();
        int timeout = -1;
        if (bus_) {
            const auto pd = bus_->getEventLoopPollData();
            fds.push_back({pd.fd, pd.events, 0});
            fds.push_back({pd.eventFd, POLLIN, 0});
            timeout = pd.getPollTimeout();
        }
        const size_t base = fds.size();
        fds.push_back({signal_fd_, POLLIN, 0});
        fds.push_back({timer_fd_, POLLIN, 0});
        fds.push_back({inotify_fd_, POLLIN, 0});
        fds.push_back({listen_fd_, POLLIN, 0});
        const size_t client_base = fds.size();
        for (const auto& c : clients_) fds.push_back({c.fd, POLLIN, 0});

        if (::poll(fds.data(), fds.size(), timeout) < 0) {
            if (errno == EINTR) continue;
            std::println(stderr, "pomod: poll: {}", std::strerror(errno));
            break;
        }

        if (bus_) {
            try {
                while (bus_->processPendingEvent()) {
                }
            } catch (const sdbus::Error& e) {
                std::println(stderr, "pomod: D-Bus: {}", e.getMessage());
            }
        }
        if (fds[base].revents & POLLIN) handle_signals();
        if (fds[base + 1].revents & POLLIN) {
            uint64_t expirations;
            [[maybe_unused]] auto n = read(timer_fd_, &expirations, sizeof expirations);
        }
        if (fds[base + 2].revents & POLLIN) handle_inotify();

        // Clients that existed at poll time; closing happens after, accepting last.
        std::vector<bool> keep(clients_.size(), true);
        for (size_t i = 0; i < clients_.size(); ++i)
            if (fds[client_base + i].revents & (POLLIN | POLLHUP | POLLERR)) keep[i] = read_client(clients_[i]);
        for (size_t i = keep.size(); i-- > 0;) {
            if (!keep[i]) {
                close(clients_[i].fd);
                clients_.erase(clients_.begin() + static_cast<long>(i));
            }
        }
        if (fds[base + 3].revents & POLLIN) accept_clients();

        for (const auto& cmd : std::exchange(pending_, {})) execute(cmd, nullptr);

        timer_.tick();
        const bool changed = process_events();
        refresh();
        save_state(changed);
        arm_timer();
    }

    save_state(true);
    std::println(stderr, "pomod: bye");
    return 0;
}

void Daemon::handle_signals() {
    signalfd_siginfo si;
    while (read(signal_fd_, &si, sizeof si) == sizeof si) {
        switch (si.ssi_signo) {
            case SIGINT:
            case SIGTERM: running_ = false; break;
            case SIGHUP: reload_config(); break;
            case SIGCHLD: reap_children(); break;
            default: break;
        }
    }
}

void Daemon::handle_inotify() {
    alignas(inotify_event) char buf[4096];
    bool reload = false;
    ssize_t n;
    while ((n = read(inotify_fd_, buf, sizeof buf)) > 0) {
        for (char* p = buf; p < buf + n;) {
            auto* ev = reinterpret_cast<inotify_event*>(p);
            if (ev->len > 0 && std::strcmp(ev->name, "config.ini") == 0) reload = true;
            p += sizeof(inotify_event) + ev->len;
        }
    }
    if (reload) {
        std::println(stderr, "pomod: config changed, reloading");
        reload_config();
    }
}

void Daemon::accept_clients() {
    for (;;) {
        const int fd = accept4(listen_fd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) break;
        clients_.push_back({.fd = fd});
    }
}

bool Daemon::read_client(Client& c) {
    bool eof = false;
    char buf[1024];
    for (;;) {
        const ssize_t n = recv(c.fd, buf, sizeof buf, 0);
        if (n > 0) {
            c.in.append(buf, static_cast<size_t>(n));
            if (c.in.size() > 8192) return false;
            continue;
        }
        if (n == 0) {
            eof = true;
            break;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        return false;
    }
    if (eof && !c.in.empty() && c.in.back() != '\n') c.in.push_back('\n');

    for (size_t pos; (pos = c.in.find('\n')) != std::string::npos;) {
        const std::string line = trim(std::string_view(c.in).substr(0, pos));
        c.in.erase(0, pos + 1);
        if (line.empty()) continue;
        if (!send_line(c.fd, execute(line, &c))) return false;
        if (!c.subscriber) return false;  // one request per connection
    }
    return !eof;
}

void Daemon::broadcast(const std::string& line) {
    std::erase_if(clients_, [&](Client& c) {
        if (!c.subscriber || send_line(c.fd, line)) return false;
        close(c.fd);
        return true;
    });
}

// ---------------------------------------------------------------- commands & events

std::string Daemon::execute(const std::string& line, Client* client) {
    std::istringstream in(line);
    std::string cmd, arg;
    in >> cmd >> arg;

    if (cmd == "start" || cmd == "resume") timer_.start();
    else if (cmd == "pause") timer_.pause();
    else if (cmd == "toggle") timer_.toggle();
    else if (cmd == "skip") timer_.skip();
    else if (cmd == "reset") timer_.reset();
    else if (cmd == "stop") timer_.stop();
    else if (cmd == "idle") timer_.idle();
    else if (cmd == "active") timer_.active();
    else if (cmd == "status") return describe(true);
    else if (cmd == "status-json") return status_json();
    else if (cmd == "waybar") {
        if (client) client->subscriber = true;
        return waybar_json();
    } else if (cmd == "reload") {
        reload_config();
    } else if (cmd == "sound") {
        if (!is_event(arg)) return std::format("error: unknown sound event '{}'", arg);
        sound_.play(arg, true);
    } else if (cmd == "quit") {
        running_ = false;
    } else if (cmd == "ping") {
        return "pong";
    } else {
        return std::format("error: unknown command '{}'", cmd);
    }
    return "ok";
}

bool Daemon::process_events() {
    const auto events = timer_.take_events();
    for (const auto& e : events) {
        switch (e.kind) {
            case Event::Kind::Start: on_start(e); break;
            case Event::Kind::End: on_end(e); break;
            case Event::Kind::Pause:
                sound_.play("pause");
                run_hook("pause", e);
                break;
            case Event::Kind::Resume:
                sound_.play("resume");
                run_hook("resume", e);
                break;
        }
    }
    return !events.empty();
}

void Daemon::on_start(const Event& e) {
    const std::string name = std::format("{}_start", phase_kind(e.phase));
    run_hook(name, e);
    if (e.manual) sound_.play(name);
}

void Daemon::on_end(const Event& e) {
    if (e.record.actual_ms >= 1000) {
        if (!append_record(e.record)) std::println(stderr, "pomod: cannot write {}", history_file().string());
        if (e.phase == Phase::Focus && local_date_key(e.record.end) == today_key_) {
            if (e.record.completed) ++today_.pomodoros;
            else ++today_.interrupted;
            today_.focus_ms += e.record.actual_ms;
        }
    }
    const std::string name = std::format("{}_end", phase_kind(e.phase));
    run_hook(name, e);
    if (e.reason == EndReason::Completed) {
        sound_.play(name);
        notify_end(e);
    }
}

void Daemon::run_hook(const std::string& name, const Event& e) {
    const auto it = cfg_.hooks.find(name);
    if (it == cfg_.hooks.end() || trim(it->second).empty()) return;
    std::vector<std::string> env = {
        "POMO_EVENT=" + name,
        std::format("POMO_PHASE={}", phase_id(e.phase)),
        std::format("POMO_TODAY={}", today_.pomodoros),
        std::format("POMO_CYCLE={}", timer_.cycle()),
    };
    if (e.kind == Event::Kind::End) {
        env.push_back(std::format("POMO_REASON={}", reason_id(e.reason)));
        env.push_back(std::format("POMO_NEXT={}", phase_id(e.next)));
    }
    spawn_process({"/bin/sh", "-c", it->second}, env);
}

void Daemon::notify_end(const Event& e) {
    const std::string next = to_lower(phase_label(e.next));
    const std::string next_len = format_human(timer_.duration_for(e.next));
    std::string summary, body;
    if (e.phase == Phase::Focus) {
        summary = cfg_.daily_goal > 0
                      ? std::format("🍅 Pomodoro done ({}/{} today)", today_.pomodoros, cfg_.daily_goal)
                      : std::format("🍅 Pomodoro done ({} today)", today_.pomodoros);
        body = e.next_started ? std::format("Your {} ({}) has started.", next, next_len)
                              : std::format("Time for a {} ({}).", next, next_len);
    } else {
        summary = std::format("{} Break over", emoji(e.phase));
        body = e.next_started ? std::format("Focus started ({}).", next_len)
                              : std::format("Ready for the next focus ({})?", next_len);
    }

    if (cfg_.notify_desktop && notifier_) {
        std::vector<std::pair<std::string, std::string>> actions;
        if (!e.next_started) actions.emplace_back("start", "Start " + next);
        try {
            notifier_->show(summary, body, cfg_.notify_icon, actions, e.next_started ? 6000 : 15000);
        } catch (const sdbus::Error& err) {
            std::println(stderr, "pomod: notification failed: {}", err.getMessage());
        }
    }
    if (cfg_.notify_hyprland) hypr_request(std::format("notify 1 6000 0 {} · {}", summary, body));
}

// ---------------------------------------------------------------- views

void Daemon::refresh_today(bool force) {
    const int key = local_date_key(now_unix());
    if (!force && key == today_key_) return;
    today_key_ = key;
    const auto days = totals_by_day(load_records());
    const auto it = days.find(key);
    today_ = it == days.end() ? DayTotals{} : it->second;
}

void Daemon::refresh() {
    refresh_today(false);
    if (std::string json = waybar_json(); json != last_waybar_) {
        last_waybar_ = json;
        broadcast(json);
    }
    if (tray_) {
        try {
            tray_->update(tray_view());
        } catch (const sdbus::Error& e) {
            std::println(stderr, "pomod: tray: {}", e.getMessage());
        }
    }
}

void Daemon::arm_timer() {
    int64_t ms = 30'000;
    if (timer_.status() == Status::Running) {
        // Wake exactly when the displayed second changes (display rounds up).
        ms = timer_.remaining_ms() % 1000;
        if (ms == 0) ms = 1000;
        ms += 2;
    }
    itimerspec its{};
    its.it_value.tv_sec = static_cast<time_t>(ms / 1000);
    its.it_value.tv_nsec = static_cast<long>(ms % 1000) * 1'000'000;
    timerfd_settime(timer_fd_, 0, &its, nullptr);
}

std::string Daemon::describe(bool precise) const {
    const Phase ph = timer_.phase();
    const Status st = timer_.status();
    const int64_t remaining = timer_.remaining_ms();

    std::string out = std::format("{} {} · {}", emoji(ph), phase_label(ph), status_id(st));
    if (st == Status::Ready) {
        out += std::format("\n{} · ready to start", format_human(timer_.duration_ms()));
    } else {
        out += std::format("\n{} left of {}", precise ? format_clock(remaining) : format_human(ceil_minute(remaining)),
                           format_human(timer_.duration_ms()));
        if (st == Status::Running) out += std::format(" · ends {}", clock_in(remaining));
    }
    const Phase up = timer_.upcoming();
    out += std::format("\nSet {}/{} · next: {} ({})", timer_.cycle(), cfg_.long_break_every,
                       to_lower(phase_label(up)), format_human(timer_.duration_for(up)));
    const std::string count = cfg_.daily_goal > 0 ? std::format("{}/{}", today_.pomodoros, cfg_.daily_goal)
                                                  : std::to_string(today_.pomodoros);
    out += std::format("\nToday: {} 🍅 · {} focus", count, format_human(today_.focus_ms));
    return out;
}

std::string Daemon::waybar_json() const {
    const Phase ph = timer_.phase();
    const Status st = timer_.status();
    const int64_t dur = timer_.duration_ms();
    const std::string alt = st == Status::Running ? phase_id(ph) : status_id(st);
    const int64_t pct = dur > 0 ? timer_.elapsed_ms() * 100 / dur : 0;
    return std::format(R"({{"text":"{}","alt":"{}","tooltip":"{}","class":["{}","{}"],"percentage":{}}})",
                       format_clock(timer_.remaining_ms()), alt, json_escape(describe(true)), phase_id(ph),
                       status_id(st), pct);
}

std::string Daemon::status_json() const {
    return std::format(
        R"({{"phase":"{}","status":"{}","duration_ms":{},"elapsed_ms":{},"remaining_ms":{},"cycle":{},"long_break_every":{},"next":"{}","today":{{"pomodoros":{},"interrupted":{},"focus_ms":{},"goal":{}}}}})",
        phase_id(timer_.phase()), status_id(timer_.status()), timer_.duration_ms(), timer_.elapsed_ms(),
        timer_.remaining_ms(), timer_.cycle(), cfg_.long_break_every, phase_id(timer_.upcoming()), today_.pomodoros,
        today_.interrupted, today_.focus_ms, cfg_.daily_goal);
}

TrayView Daemon::tray_view() const {
    const Phase ph = timer_.phase();
    const Status st = timer_.status();
    TrayView v;
    v.mode = st == Status::Running ? IconMode::Running : st == Status::Paused ? IconMode::Paused : IconMode::Ready;
    v.rgb = st == Status::Paused ? kColorPaused : phase_color(ph);
    v.fraction = timer_.duration_ms() > 0
                     ? static_cast<double>(timer_.remaining_ms()) / static_cast<double>(timer_.duration_ms())
                     : 1.0;
    v.tip_title = "Pomodoro";
    v.tip_body = describe(false);
    v.toggle_label = st == Status::Running  ? "Pause"
                     : st == Status::Paused ? "Resume"
                                            : "Start " + to_lower(phase_label(ph));
    v.skip_label = "Skip to " + to_lower(phase_label(ph == Phase::Focus ? timer_.upcoming() : Phase::Focus));
    v.can_reset = st != Status::Ready;
    const std::string count = cfg_.daily_goal > 0 ? std::format("{}/{}", today_.pomodoros, cfg_.daily_goal)
                                                  : std::to_string(today_.pomodoros);
    v.today_label = std::format("Today: {} 🍅 · {} focus", count, format_human(today_.focus_ms));
    v.durations_label = std::format("Focus {} · breaks {} / {}", format_human(cfg_.focus_ms),
                                    format_human(cfg_.short_break_ms), format_human(cfg_.long_break_ms));
    return v;
}

}  // namespace pomo
