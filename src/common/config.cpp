#include "config.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <format>
#include <fstream>
#include <sstream>

namespace pomo {

const char *const kDefaultConfig =
    R"(# pomo configuration. pomod reloads this file automatically when it changes.
# Change values here or with:  pomo set <key> <value>   (e.g. pomo set focus 50m)
# Durations: 25 (minutes), 25m, 90s, 1h30m

[timer]
focus = 25m
short_break = 5m
long_break = 15m
# A long break replaces the short one after this many completed focus sessions
long_break_every = 4
# Start the next phase automatically when one ends
auto_start_breaks = true
auto_start_focus = false
# Pomodoros per day; shown in tooltips and stats (0 = no goal)
daily_goal = 8

[sound]
enabled = true
# 0.0 - 1.0
volume = 0.8
# One file per event; leave empty to mute that event. Any format pw-play/paplay plays.
#   *_start plays when you start/skip into a phase, *_end when a phase runs out.
#   When a phase auto-starts after another ends, only the *_end sound plays.
focus_start = /usr/share/sounds/freedesktop/stereo/service-login.oga
focus_end = /usr/share/sounds/freedesktop/stereo/complete.oga
break_start = /usr/share/sounds/freedesktop/stereo/message-new-instant.oga
break_end = /usr/share/sounds/freedesktop/stereo/alarm-clock-elapsed.oga
pause =
resume =
# Custom player instead of pw-play/paplay. Placeholders: {file} {volume} (0-1) {volume100} (0-100)
#   command = mpv --really-quiet --no-video --volume={volume100} {file}
command =

[notify]
# Desktop notification (swaync, mako, dunst...) when a phase ends, with a "Start" button
desktop = true
# Hyprland's built-in overlay notification (hyprctl notify)
hyprland = false
icon = alarm-symbolic

[hooks]
# Shell commands run on events (via /bin/sh -c).
# Environment: POMO_EVENT POMO_PHASE POMO_REASON POMO_NEXT POMO_TODAY POMO_CYCLE
# Examples:
#   focus_start = swaync-client --dnd-on
#   focus_end = swaync-client --dnd-off
#   break_start = hyprctl dispatch workspace name:break
focus_start =
focus_end =
break_start =
break_end =
pause =
resume =
)";

namespace {

std::string expand_home(const std::string &v) {
  if (v.starts_with("~/")) {
    if (const char *home = std::getenv("HOME"))
      return std::string(home) + v.substr(1);
  }
  return v;
}

} // namespace

bool is_event(std::string_view name) {
  return std::ranges::find(kEvents, name) != kEvents.end();
}

std::map<std::string, std::string, std::less<>> default_sounds() {
  const std::string dir = "/usr/share/sounds/freedesktop/stereo/";
  return {
      {"focus_start", dir + "service-login.oga"},
      {"focus_end", dir + "complete.oga"},
      {"break_start", dir + "message-new-instant.oga"},
      {"break_end", dir + "alarm-clock-elapsed.oga"},
      {"pause", ""},
      {"resume", ""},
  };
}

std::optional<std::string> apply_setting(Config &c, std::string_view sec,
                                         std::string_view key,
                                         const std::string &val) {
  using Result = std::optional<std::string>;

  auto duration = [&](int64_t &out) -> Result {
    auto d = parse_duration_ms(val);
    if (!d)
      return std::format(
          "invalid duration '{}' (examples: 25, 25m, 90s, 1h30m; max 24h)",
          val);
    out = *d;
    return std::nullopt;
  };
  auto boolean = [&](bool &out) -> Result {
    auto b = parse_bool(val);
    if (!b)
      return std::format("invalid boolean '{}' (use true or false)", val);
    out = *b;
    return std::nullopt;
  };
  auto integer = [&](int &out, int lo, int hi) -> Result {
    int v = 0;
    auto [p, ec] = std::from_chars(val.data(), val.data() + val.size(), v);
    if (ec != std::errc{} || p != val.data() + val.size() || v < lo || v > hi)
      return std::format("invalid number '{}' (expected {}-{})", val, lo, hi);
    out = v;
    return std::nullopt;
  };

  if (sec == "timer") {
    if (key == "focus")
      return duration(c.focus_ms);
    if (key == "short_break")
      return duration(c.short_break_ms);
    if (key == "long_break")
      return duration(c.long_break_ms);
    if (key == "long_break_every")
      return integer(c.long_break_every, 1, 100);
    if (key == "auto_start_breaks")
      return boolean(c.auto_start_breaks);
    if (key == "auto_start_focus")
      return boolean(c.auto_start_focus);
    if (key == "daily_goal")
      return integer(c.daily_goal, 0, 100);
  } else if (sec == "sound") {
    if (key == "enabled")
      return boolean(c.sound_enabled);
    if (key == "volume") {
      double v = 0;
      auto [p, ec] = std::from_chars(val.data(), val.data() + val.size(), v);
      if (ec != std::errc{} || p != val.data() + val.size())
        return std::format("invalid volume '{}'", val);
      if (v > 1.0 && v <= 100.0)
        v /= 100.0; // accept percentages too
      if (v < 0.0 || v > 1.0)
        return std::format("volume '{}' out of range (0.0-1.0)", val);
      c.sound_volume = v;
      return std::nullopt;
    }
    if (key == "command") {
      c.sound_command = val;
      return std::nullopt;
    }
    if (is_event(key)) {
      c.sounds[std::string(key)] = expand_home(val);
      return std::nullopt;
    }
  } else if (sec == "notify") {
    if (key == "desktop")
      return boolean(c.notify_desktop);
    if (key == "hyprland")
      return boolean(c.notify_hyprland);
    if (key == "icon") {
      c.notify_icon = val;
      return std::nullopt;
    }
  } else if (sec == "hooks") {
    if (is_event(key)) {
      c.hooks[std::string(key)] = val;
      return std::nullopt;
    }
  }
  return std::format("unknown setting '{}.{}'", sec, key);
}

Config load_config(const fs::path &path, std::vector<std::string> *warnings) {
  Config cfg;
  std::ifstream in(path);
  if (!in)
    return cfg;

  std::string line, section;
  int lineno = 0;
  while (std::getline(in, line)) {
    ++lineno;
    const std::string t = trim(line);
    if (t.empty() || t[0] == '#' || t[0] == ';')
      continue;
    if (t.front() == '[') {
      if (t.back() != ']') {
        if (warnings)
          warnings->push_back(std::format("{}:{}: malformed section header",
                                          path.string(), lineno));
        continue;
      }
      section = trim(std::string_view(t).substr(1, t.size() - 2));
      continue;
    }
    const auto eq = t.find('=');
    if (eq == std::string::npos) {
      if (warnings)
        warnings->push_back(std::format("{}:{}: expected 'key = value'",
                                        path.string(), lineno));
      continue;
    }
    const std::string key = trim(std::string_view(t).substr(0, eq));
    std::string val = trim(std::string_view(t).substr(eq + 1));
    if (val.size() >= 2 && val.front() == '"' && val.back() == '"')
      val = val.substr(1, val.size() - 2);
    if (auto err = apply_setting(cfg, section, key, val); err && warnings)
      warnings->push_back(
          std::format("{}:{}: {}", path.string(), lineno, *err));
  }
  return cfg;
}

void ensure_default_config(const fs::path &path) {
  std::error_code ec;
  if (fs::exists(path, ec))
    return;
  fs::create_directories(path.parent_path(), ec);
  std::ofstream(path) << kDefaultConfig;
}

std::vector<std::string> known_keys() {
  std::vector<std::string> keys = {
      "timer.focus",
      "timer.short_break",
      "timer.long_break",
      "timer.long_break_every",
      "timer.auto_start_breaks",
      "timer.auto_start_focus",
      "timer.daily_goal",
      "sound.enabled",
      "sound.volume",
      "sound.command",
      "notify.desktop",
      "notify.hyprland",
      "notify.icon",
  };
  for (auto e : kEvents)
    keys.push_back(std::format("sound.{}", e));
  for (auto e : kEvents)
    keys.push_back(std::format("hooks.{}", e));
  return keys;
}

std::optional<std::string> resolve_key(const std::string &key,
                                       std::string *error) {
  const auto keys = known_keys();
  if (key.find('.') != std::string::npos) {
    if (std::ranges::find(keys, key) != keys.end())
      return key;
    if (error)
      *error = std::format("unknown setting '{}'", key);
    return std::nullopt;
  }
  std::vector<std::string> matches;
  for (const auto &k : keys)
    if (k.substr(k.find('.') + 1) == key)
      matches.push_back(k);
  if (matches.size() == 1)
    return matches.front();
  if (error) {
    if (matches.empty())
      *error = std::format("unknown setting '{}' (see `pomo set --list`)", key);
    else {
      std::string list;
      for (const auto &m : matches)
        list += (list.empty() ? "" : ", ") + m;
      *error = std::format("'{}' is ambiguous: {}", key, list);
    }
  }
  return std::nullopt;
}

std::optional<std::string> set_config_value(const fs::path &path,
                                            const std::string &dotted,
                                            const std::string &value) {
  const auto dot = dotted.find('.');
  if (dot == std::string::npos)
    return std::format("expected section.key, got '{}'", dotted);
  const std::string sec = dotted.substr(0, dot), key = dotted.substr(dot + 1);

  Config scratch;
  if (auto err = apply_setting(scratch, sec, key, value))
    return err;

  ensure_default_config(path);
  std::vector<std::string> lines;
  {
    std::ifstream in(path);
    for (std::string l; std::getline(in, l);)
      lines.push_back(l);
  }

  const std::string new_line = value.empty() ? key + " =" : key + " = " + value;
  std::string current;
  int last_in_section = -1;
  bool replaced = false;
  for (size_t i = 0; i < lines.size() && !replaced; ++i) {
    const std::string t = trim(lines[i]);
    if (t.starts_with('[') && t.ends_with(']')) {
      current = trim(std::string_view(t).substr(1, t.size() - 2));
      if (current == sec)
        last_in_section = static_cast<int>(i);
      continue;
    }
    if (current != sec || t.empty())
      continue;
    last_in_section = static_cast<int>(i);
    if (t[0] == '#' || t[0] == ';')
      continue;
    const auto eq = t.find('=');
    if (eq != std::string::npos &&
        trim(std::string_view(t).substr(0, eq)) == key) {
      lines[i] = new_line;
      replaced = true;
    }
  }
  if (!replaced) {
    if (last_in_section >= 0) {
      lines.insert(lines.begin() + last_in_section + 1, new_line);
    } else {
      lines.push_back("");
      lines.push_back("[" + sec + "]");
      lines.push_back(new_line);
    }
  }

  const fs::path tmp = path.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    for (const auto &l : lines)
      out << l << '\n';
    if (!out)
      return std::format("cannot write {}", tmp.string());
  }
  std::error_code ec;
  fs::rename(tmp, path, ec);
  if (ec)
    return std::format("cannot replace {}: {}", path.string(), ec.message());
  return std::nullopt;
}

} // namespace pomo
