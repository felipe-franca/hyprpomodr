#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace pomo {

namespace fs = std::filesystem;

// XDG locations
fs::path config_dir();    // $XDG_CONFIG_HOME/pomo
fs::path config_file();   // $XDG_CONFIG_HOME/pomo/config.ini
fs::path state_dir();     // $XDG_STATE_HOME/pomo
fs::path data_dir();      // $XDG_DATA_HOME/pomo
fs::path history_file();  // $XDG_DATA_HOME/pomo/history.tsv
fs::path socket_path();   // $XDG_RUNTIME_DIR/pomo.sock

std::string trim(std::string_view s);
std::string to_lower(std::string_view s);

// "25" (minutes), "25m", "90s", "1h30m", "1h 30m", "45 min"
std::optional<int64_t> parse_duration_ms(std::string_view s);
std::optional<bool> parse_bool(std::string_view s);

std::string format_clock(int64_t ms);  // 05:00, 1:02:03 (seconds rounded up)
std::string format_human(int64_t ms);  // 45s, 25m, 1h 05m

std::string json_escape(std::string_view s);
std::string shell_quote(std::string_view s);
void replace_all(std::string& s, std::string_view from, std::string_view to);

int64_t now_unix();
int local_date_key(int64_t unix_seconds);  // yyyymmdd in local time

}  // namespace pomo
