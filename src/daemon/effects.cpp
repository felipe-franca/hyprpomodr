#include "effects.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <print>
#include <set>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace pomo {

namespace {
std::set<pid_t> g_children;
}

pid_t spawn_process(const std::vector<std::string>& argv, const std::vector<std::string>& extra_env) {
    if (argv.empty()) return -1;

    std::vector<std::string> env;
    for (char** e = environ; *e; ++e) {
        const std::string_view kv(*e);
        const std::string_view name = kv.substr(0, kv.find('='));
        const bool overridden = std::ranges::any_of(extra_env, [&](const std::string& x) {
            return x.size() > name.size() && x.starts_with(name) && x[name.size()] == '=';
        });
        if (!overridden) env.emplace_back(kv);
    }
    env.insert(env.end(), extra_env.begin(), extra_env.end());

    std::vector<char*> envp, args;
    for (auto& s : env) envp.push_back(s.data());
    envp.push_back(nullptr);
    for (const auto& s : argv) args.push_back(const_cast<char*>(s.c_str()));
    args.push_back(nullptr);

    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    sigset_t none, defaults;
    sigemptyset(&none);
    posix_spawnattr_setsigmask(&attr, &none);
    sigemptyset(&defaults);
    for (int sig : {SIGPIPE, SIGCHLD, SIGINT, SIGTERM, SIGHUP}) sigaddset(&defaults, sig);
    posix_spawnattr_setsigdefault(&attr, &defaults);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSID);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);

    pid_t pid = -1;
    const int rc = posix_spawnp(&pid, args[0], &actions, &attr, args.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);

    if (rc != 0) {
        std::println(stderr, "pomod: cannot run '{}': {}", argv[0], std::strerror(rc));
        return -1;
    }
    g_children.insert(pid);
    return pid;
}

void reap_children() {
    int status = 0;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) g_children.erase(pid);
}

std::optional<fs::path> find_executable(std::string_view name) {
    const char* path = std::getenv("PATH");
    std::string_view rest = path ? path : "/usr/local/bin:/usr/bin:/bin";
    while (!rest.empty()) {
        const auto colon = rest.find(':');
        const std::string_view dir = rest.substr(0, colon);
        if (!dir.empty()) {
            fs::path candidate = fs::path(dir) / name;
            if (access(candidate.c_str(), X_OK) == 0) return candidate;
        }
        if (colon == std::string_view::npos) break;
        rest.remove_prefix(colon + 1);
    }
    return std::nullopt;
}

void SoundPlayer::configure(const Config& cfg) {
    cfg_ = cfg;
    if (!probed_) {
        pw_play_ = find_executable("pw-play");
        paplay_ = find_executable("paplay");
        probed_ = true;
    }
}

void SoundPlayer::play(std::string_view event, bool force) {
    if (!cfg_.sound_enabled && !force) return;
    const auto it = cfg_.sounds.find(event);
    if (it == cfg_.sounds.end() || it->second.empty()) return;
    const std::string& file = it->second;

    std::error_code ec;
    if (!fs::exists(file, ec)) {
        std::println(stderr, "pomod: sound for {} not found: {}", event, file);
        return;
    }

    // Never stack sounds: cut the previous one short.
    if (last_ > 0 && g_children.contains(last_)) kill(-last_, SIGTERM);

    const double vol = cfg_.sound_volume;
    std::vector<std::string> argv;
    if (!cfg_.sound_command.empty()) {
        std::string cmd = cfg_.sound_command;
        replace_all(cmd, "{file}", shell_quote(file));
        replace_all(cmd, "{volume100}", std::to_string(static_cast<int>(std::lround(vol * 100))));
        replace_all(cmd, "{volume}", std::format("{:.2f}", vol));
        argv = {"/bin/sh", "-c", cmd};
    } else if (pw_play_) {
        argv = {pw_play_->string(), std::format("--volume={:.2f}", vol), file};
    } else if (paplay_) {
        argv = {paplay_->string(), std::format("--volume={}", static_cast<int>(vol * 65536)), file};
    } else {
        if (!warned_no_player_) std::println(stderr, "pomod: no sound player (pw-play/paplay) found; set sound.command");
        warned_no_player_ = true;
        return;
    }
    last_ = spawn_process(argv);
}

std::optional<std::string> hypr_request(const std::string& request) {
    const char* sig = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    if (!sig || !*sig || !runtime || !*runtime) return std::nullopt;

    const std::string path = std::format("{}/hypr/{}/.socket.sock", runtime, sig);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof(addr.sun_path)) return std::nullopt;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);

    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return std::nullopt;
    timeval tv{.tv_sec = 1, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);

    std::optional<std::string> reply;
    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0 &&
        send(fd, request.data(), request.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(request.size())) {
        reply.emplace();
        char buf[4096];
        ssize_t n;
        while ((n = recv(fd, buf, sizeof buf, 0)) > 0) reply->append(buf, static_cast<size_t>(n));
    }
    close(fd);
    return reply;
}

}  // namespace pomo
