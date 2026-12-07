// pomo: command-line client for pomod.
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <format>
#include <optional>
#include <print>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

#include "config.hpp"
#include "stats.hpp"
#include "util.hpp"

using namespace pomo;

namespace {

constexpr const char *kUsage = R"(pomo - pomodoro timer for Hyprland / Waybar

Usage: pomo <command> [args]

Timer
  toggle                start / pause
  start | pause | resume
  skip                  end this phase, go to the next
  reset                 restart the current phase
  stop                  reset the whole set back to a fresh focus
  status [--json]       show the current state (default command)

Settings  (~/.config/pomo/config.ini, applied immediately)
  set <key> <value>     e.g. pomo set focus 50m · pomo set short_break 10m
                             pomo set long_break 20m · pomo set daily_goal 6
  set --list            list every setting
  config [path|check]   print the config file / validate it

Statistics
  stats [--days N] [--json]

Integration
  waybar                stream JSON for a Waybar custom module
  idle | active         pause on idle / resume after (for hypridle)
  sound <event>         play an event sound (focus_start focus_end break_start break_end pause resume)
  reload | quit         control the daemon
)";

int connect_daemon() {
  const std::string path = socket_path().string();
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (path.size() >= sizeof(addr.sun_path))
    return -1;
  std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
  const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0)
    return -1;
  if (connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0) {
    close(fd);
    return -1;
  }
  return fd;
}

bool write_all(int fd, std::string_view data) {
  while (!data.empty()) {
    const ssize_t n = write(fd, data.data(), data.size());
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return false;
    data.remove_prefix(static_cast<size_t>(n));
  }
  return true;
}

std::optional<std::string> request(const std::string &line) {
  const int fd = connect_daemon();
  if (fd < 0)
    return std::nullopt;
  write_all(fd, line + "\n");
  shutdown(fd, SHUT_WR);
  std::string reply;
  char buf[4096];
  ssize_t n;
  while ((n = read(fd, buf, sizeof buf)) > 0)
    reply.append(buf, static_cast<size_t>(n));
  close(fd);
  while (!reply.empty() && reply.back() == '\n')
    reply.pop_back();
  return reply;
}

int daemon_down() {
  std::println(stderr, "pomo: pomod is not running (add `exec-once = pomod` to "
                       "hyprland.conf, or run `pomod &`)");
  return 1;
}

int send_command(const std::string &line, bool print_reply) {
  const auto reply = request(line);
  if (!reply)
    return daemon_down();
  if (reply->starts_with("error:")) {
    std::println(stderr, "pomo: {}", reply->substr(7));
    return 1;
  }
  if (print_reply)
    std::println("{}", *reply);
  return 0;
}

// ---------------------------------------------------------------- waybar

[[noreturn]] void cmd_waybar() {
  const std::string offline =
      R"({"text":"","alt":"offline","class":"offline","tooltip":"pomod is not running"})";
  std::string last;
  auto emit = [&](const std::string &line) {
    if (line == last)
      return;
    last = line;
    if (!write_all(STDOUT_FILENO, line + "\n"))
      std::exit(0); // Waybar went away
  };
  for (;;) {
    const int fd = connect_daemon();
    if (fd < 0) {
      emit(offline);
      sleep(2);
      continue;
    }
    write_all(fd, "waybar\n");
    std::string buf;
    char tmp[4096];
    ssize_t n;
    while ((n = read(fd, tmp, sizeof tmp)) > 0) {
      buf.append(tmp, static_cast<size_t>(n));
      for (size_t pos; (pos = buf.find('\n')) != std::string::npos;) {
        emit(buf.substr(0, pos));
        buf.erase(0, pos + 1);
      }
    }
    close(fd);
    emit(offline);
    sleep(1);
  }
}

// ---------------------------------------------------------------- stats

struct Style {
  bool on = isatty(STDOUT_FILENO) != 0;
  std::string bold(std::string_view s) const {
    return on ? std::format("\033[1m{}\033[0m", s) : std::string(s);
  }
  std::string dim(std::string_view s) const {
    return on ? std::format("\033[2m{}\033[0m", s) : std::string(s);
  }
  std::string red(std::string_view s) const {
    return on ? std::format("\033[31m{}\033[0m", s) : std::string(s);
  }
  std::string green(std::string_view s) const {
    return on ? std::format("\033[32m{}\033[0m", s) : std::string(s);
  }
};

std::string date_str(std::chrono::sys_days d) {
  const std::chrono::year_month_day ymd{d};
  return std::format("{:04}-{:02}-{:02}", static_cast<int>(ymd.year()),
                     static_cast<unsigned>(ymd.month()),
                     static_cast<unsigned>(ymd.day()));
}

std::string weekday_str(std::chrono::sys_days d) {
  static constexpr const char *kNames[] = {"Sun", "Mon", "Tue", "Wed",
                                           "Thu", "Fri", "Sat"};
  return kNames[std::chrono::weekday{d}.c_encoding()];
}

int cmd_stats(const std::vector<std::string> &args) {
  using namespace std::chrono;
  int ndays = 7;
  bool json = false;
  for (size_t i = 0; i < args.size(); ++i) {
    if (args[i] == "--json")
      json = true;
    else if ((args[i] == "--days" || args[i] == "-d") && i + 1 < args.size())
      ndays = std::atoi(args[++i].c_str());
    else {
      std::println(stderr, "pomo: stats [--days N] [--json]");
      return 2;
    }
  }
  ndays = std::clamp(ndays, 1, 366);

  const Config cfg = load_config(config_file(), nullptr);
  const auto records = load_records();
  const auto by_day = totals_by_day(records);
  const sys_days today = today_local();
  auto on = [&](sys_days d) {
    const auto it = by_day.find(day_key(d));
    return it == by_day.end() ? DayTotals{} : it->second;
  };
  auto add = [](DayTotals &a, const DayTotals &b) {
    a.pomodoros += b.pomodoros;
    a.interrupted += b.interrupted;
    a.focus_ms += b.focus_ms;
    a.break_ms += b.break_ms;
  };

  const DayTotals t_today = on(today);
  DayTotals t_week, t_month, t_all;
  const int since_monday =
      static_cast<int>((weekday{today}.c_encoding() + 6) % 7);
  for (int i = 0; i <= since_monday; ++i)
    add(t_week, on(today - days{i}));
  for (int i = 0; i < 30; ++i)
    add(t_month, on(today - days{i}));
  for (const auto &[k, v] : by_day)
    add(t_all, v);

  // streaks: consecutive days with at least one completed pomodoro
  int streak = 0;
  {
    sys_days d = today;
    if (on(d).pomodoros == 0)
      d -= days{1};
    while (on(d).pomodoros > 0) {
      ++streak;
      d -= days{1};
    }
  }
  int best_streak = 0, run = 0, active_days = 0, best_day_count = 0;
  std::optional<sys_days> prev, best_day;
  for (const auto &[k, v] : by_day) {
    const sys_days d = key_to_days(k);
    if (v.pomodoros == 0)
      run = 0;
    else {
      run = (run > 0 && prev && d - *prev == days{1}) ? run + 1 : 1;
      ++active_days;
    }
    if (v.pomodoros > best_day_count) {
      best_day_count = v.pomodoros;
      best_day = d;
    }
    prev = d;
    best_streak = std::max(best_streak, run);
  }

  // focus minutes by hour of day (start hour)
  std::array<int64_t, 24> by_hour{};
  for (const auto &r : records) {
    if (r.phase != "focus")
      continue;
    const std::time_t t = static_cast<std::time_t>(r.start);
    std::tm tm{};
    localtime_r(&t, &tm);
    by_hour[static_cast<size_t>(tm.tm_hour)] += r.actual_ms;
  }
  const auto peak = std::ranges::max_element(by_hour);
  const int peak_hour =
      *peak > 0 ? static_cast<int>(peak - by_hour.begin()) : -1;

  const int attempts = t_all.pomodoros + t_all.interrupted;
  const int completion = attempts > 0 ? t_all.pomodoros * 100 / attempts : 0;

  if (json) {
    auto obj = [](const DayTotals &t) {
      return std::format(
          R"({{"pomodoros":{},"interrupted":{},"focus_ms":{},"break_ms":{}}})",
          t.pomodoros, t.interrupted, t.focus_ms, t.break_ms);
    };
    std::string list;
    for (int i = ndays - 1; i >= 0; --i) {
      const sys_days d = today - days{i};
      const DayTotals t = on(d);
      list += std::format(
          R"({}{{"date":"{}","pomodoros":{},"interrupted":{},"focus_ms":{}}})",
          list.empty() ? "" : ",", date_str(d), t.pomodoros, t.interrupted,
          t.focus_ms);
    }
    std::println(
        R"({{"today":{},"week":{},"last_30_days":{},"all_time":{},"daily_goal":{},"streak":{},"best_streak":{},"active_days":{},"completion_pct":{},"peak_hour":{},"days":[{}]}})",
        obj(t_today), obj(t_week), obj(t_month), obj(t_all), cfg.daily_goal,
        streak, best_streak, active_days, completion, peak_hour, list);
    return 0;
  }

  const Style s;
  auto line = [&](std::string_view label, const DayTotals &t, bool goal) {
    const std::string count =
        goal && cfg.daily_goal > 0
            ? std::format("{}/{}", t.pomodoros, cfg.daily_goal)
            : std::to_string(t.pomodoros);
    std::println("  {:<12}{:>7}   {:>8} focus", label, count,
                 format_human(t.focus_ms));
  };

  std::println("{}\n", s.bold("Pomodoro statistics"));
  line("Today", t_today, true);
  line("This week", t_week, false);
  line("Last 30 days", t_month, false);
  line("All time", t_all, false);
  std::println("");
  std::println("  {:<12}{} day{} {}", "Streak", streak, streak == 1 ? "" : "s",
               s.dim(std::format("(best {})", best_streak)));
  if (attempts > 0)
    std::println("  {:<12}{}% {}", "Completion", completion,
                 s.dim(std::format("({} of {} focus sessions finished)",
                                   t_all.pomodoros, attempts)));
  if (active_days > 0)
    std::println("  {:<12}{:.1f} {}", "Daily avg",
                 static_cast<double>(t_all.pomodoros) / active_days,
                 s.dim(std::format("over {} active day{}", active_days,
                                   active_days == 1 ? "" : "s")));
  if (best_day)
    std::println("  {:<12}{} {}", "Best day", best_day_count,
                 s.dim(std::format("on {}", date_str(*best_day))));
  if (peak_hour >= 0)
    std::println("  {:<12}{:02}:00-{:02}:00", "Peak hour", peak_hour,
                 (peak_hour + 1) % 24);

  // bar chart
  int scale = std::max(cfg.daily_goal, 1);
  for (int i = 0; i < ndays; ++i)
    scale = std::max(scale, on(today - days{i}).pomodoros);
  constexpr int kWidth = 24;
  std::println("\n  {}", s.bold(std::format("Last {} days", ndays)));
  for (int i = ndays - 1; i >= 0; --i) {
    const sys_days d = today - days{i};
    const DayTotals t = on(d);
    const int filled = t.pomodoros * kWidth / scale;
    std::string bar;
    for (int k = 0; k < filled; ++k)
      bar += "█";
    std::string rest;
    for (int k = filled; k < kWidth; ++k)
      rest += "░";
    const bool hit = cfg.daily_goal > 0 && t.pomodoros >= cfg.daily_goal;
    const std::string ymd = date_str(d);
    std::println("  {} {}  {}{} {:>3} {:>8}{}", weekday_str(d), ymd.substr(5),
                 s.red(bar), s.dim(rest), t.pomodoros,
                 t.focus_ms > 0 ? format_human(t.focus_ms) : "-",
                 hit ? s.green(" ✓") : "");
  }
  if (records.empty())
    std::println(
        "\n  {}",
        s.dim(
            "No sessions recorded yet. Finish a focus session to see stats."));
  return 0;
}

// ---------------------------------------------------------------- settings

int cmd_set(const std::vector<std::string> &args) {
  if (!args.empty() && args[0] == "--list") {
    for (const auto &k : known_keys())
      std::println("{}", k);
    return 0;
  }
  if (args.empty()) {
    std::println(stderr,
                 "pomo: set <key> <value>   (pomo set --list for keys)");
    return 2;
  }
  std::string err;
  const auto key = resolve_key(args[0], &err);
  if (!key) {
    std::println(stderr, "pomo: {}", err);
    return 1;
  }
  std::string value;
  for (size_t i = 1; i < args.size(); ++i)
    value += (i > 1 ? " " : "") + args[i];
  if (auto e = set_config_value(config_file(), *key, value)) {
    std::println(stderr, "pomo: {}", *e);
    return 1;
  }
  std::println("{} = {}", *key, value);
  request("reload"); // the daemon also watches the file; this is just faster
  return 0;
}

int cmd_config(const std::vector<std::string> &args) {
  const fs::path path = config_file();
  ensure_default_config(path);
  if (!args.empty() && args[0] == "path") {
    std::println("{}", path.string());
    return 0;
  }
  std::vector<std::string> warnings;
  const Config cfg = load_config(path, &warnings);
  if (!args.empty() && args[0] == "check") {
    for (const auto &w : warnings)
      std::println(stderr, "{}", w);
    if (warnings.empty())
      std::println("{}: ok", path.string());
    return warnings.empty() ? 0 : 1;
  }
  std::println("{}", path.string());
  std::println("  focus {} · short break {} · long break {} every {}",
               format_human(cfg.focus_ms), format_human(cfg.short_break_ms),
               format_human(cfg.long_break_ms), cfg.long_break_every);
  std::println(
      "  auto-start breaks: {} · auto-start focus: {} · daily goal: {}",
      cfg.auto_start_breaks, cfg.auto_start_focus, cfg.daily_goal);
  std::println("  sounds: {} (volume {:.0f}%)",
               cfg.sound_enabled ? "on" : "off", cfg.sound_volume * 100);
  for (const auto &w : warnings)
    std::println(stderr, "warning: {}", w);
  return 0;
}

} // namespace

int main(int argc, char **argv) {
  std::vector<std::string> args(argv + 1, argv + argc);
  const std::string cmd = args.empty() ? "status" : args[0];
  const std::vector<std::string> rest =
      args.empty() ? std::vector<std::string>{}
                   : std::vector(args.begin() + 1, args.end());

  if (cmd == "help" || cmd == "-h" || cmd == "--help") {
    std::print("{}", kUsage);
    return 0;
  }
  if (cmd == "--version" || cmd == "version") {
    std::println("pomo {}", POMO_VERSION);
    return 0;
  }
  if (cmd == "waybar")
    cmd_waybar();
  if (cmd == "stats")
    return cmd_stats(rest);
  if (cmd == "set")
    return cmd_set(rest);
  if (cmd == "config")
    return cmd_config(rest);
  if (cmd == "status") {
    const bool json = !rest.empty() && rest[0] == "--json";
    return send_command(json ? "status-json" : "status", true);
  }
  if (cmd == "sound") {
    if (rest.empty() || !is_event(rest[0])) {
      std::println(
          stderr, "pomo: sound "
                  "<focus_start|focus_end|break_start|break_end|pause|resume>");
      return 2;
    }
    return send_command("sound " + rest[0], false);
  }
  static const std::vector<std::string> kControl = {
      "start", "pause", "resume", "toggle", "skip", "reset",
      "stop",  "idle",  "active", "reload", "quit"};
  if (std::ranges::find(kControl, cmd) != kControl.end())
    return send_command(cmd, false);

  std::println(stderr, "pomo: unknown command '{}'\n", cmd);
  std::print(stderr, "{}", kUsage);
  return 2;
}
