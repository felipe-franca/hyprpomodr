#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "util.hpp"

namespace pomo {

// Events that can have a sound and/or a hook attached.
inline constexpr std::array<std::string_view, 6> kEvents{
    "focus_start", "focus_end", "break_start", "break_end", "pause", "resume"};

bool is_event(std::string_view name);
std::map<std::string, std::string, std::less<>> default_sounds();

struct Config {
  // [timer]
  int64_t focus_ms = 25 * 60'000;
  int64_t short_break_ms = 5 * 60'000;
  int64_t long_break_ms = 15 * 60'000;
  int long_break_every = 4;
  bool auto_start_breaks = true;
  bool auto_start_focus = false;
  int daily_goal = 8;

  // [sound]
  bool sound_enabled = true;
  double sound_volume = 0.8;
  std::string sound_command; // custom player template, empty = pw-play/paplay
  std::map<std::string, std::string, std::less<>> sounds = default_sounds();

  // [notify]
  bool notify_desktop = true;
  bool notify_hyprland = false;
  std::string notify_icon = "alarm-symbolic";

  // [hooks]
  std::map<std::string, std::string, std::less<>> hooks;
};

extern const char *const kDefaultConfig;

// Applies one setting. Returns an error message when the key or value is
// invalid.
std::optional<std::string> apply_setting(Config &cfg, std::string_view section,
                                         std::string_view key,
                                         const std::string &value);

Config load_config(const fs::path &path, std::vector<std::string> *warnings);
void ensure_default_config(const fs::path &path);

std::vector<std::string> known_keys();
// "focus" -> "timer.focus". Error message on unknown/ambiguous key.
std::optional<std::string> resolve_key(const std::string &key,
                                       std::string *error);
// Rewrites one "section.key" in the config file, keeping comments. Returns an
// error message.
std::optional<std::string> set_config_value(const fs::path &path,
                                            const std::string &dotted_key,
                                            const std::string &value);

} // namespace pomo
