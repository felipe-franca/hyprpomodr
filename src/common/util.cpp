#include "util.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <format>
#include <unistd.h>

namespace pomo {

namespace {

fs::path xdg_dir(const char* var, const char* fallback) {
    if (const char* v = std::getenv(var); v && v[0] == '/') return fs::path(v);
    const char* home = std::getenv("HOME");
    return fs::path(home && *home ? home : "/tmp") / fallback;
}

bool all_digits(std::string_view v) {
    return !v.empty() && v.size() <= 6 &&
           std::ranges::all_of(v, [](unsigned char c) { return std::isdigit(c) != 0; });
}

}  // namespace

fs::path config_dir() { return xdg_dir("XDG_CONFIG_HOME", ".config") / "pomo"; }
fs::path config_file() { return config_dir() / "config.ini"; }
fs::path state_dir() { return xdg_dir("XDG_STATE_HOME", ".local/state") / "pomo"; }
fs::path data_dir() { return xdg_dir("XDG_DATA_HOME", ".local/share") / "pomo"; }
fs::path history_file() { return data_dir() / "history.tsv"; }

fs::path socket_path() {
    if (const char* v = std::getenv("XDG_RUNTIME_DIR"); v && v[0] == '/') return fs::path(v) / "pomo.sock";
    return fs::path(std::format("/tmp/pomo-{}.sock", getuid()));
}

std::string trim(std::string_view s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string_view::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n");
    return std::string(s.substr(b, e - b + 1));
}

std::string to_lower(std::string_view s) {
    std::string out(s);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::optional<int64_t> parse_duration_ms(std::string_view in) {
    constexpr int64_t kMax = 24LL * 3600 * 1000;
    const std::string s = trim(in);
    if (s.empty()) return std::nullopt;

    if (all_digits(s)) {
        const int64_t v = std::stoll(s) * 60'000;
        if (v <= 0 || v > kMax) return std::nullopt;
        return v;
    }

    int64_t total = 0;
    size_t i = 0;
    while (i < s.size()) {
        if (std::isspace(static_cast<unsigned char>(s[i]))) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j]))) ++j;
        if (!all_digits(std::string_view(s).substr(i, j - i))) return std::nullopt;
        const int64_t n = std::stoll(s.substr(i, j - i));

        while (j < s.size() && s[j] == ' ') ++j;
        size_t k = j;
        while (k < s.size() && std::isalpha(static_cast<unsigned char>(s[k]))) ++k;
        const std::string unit = to_lower(std::string_view(s).substr(j, k - j));

        int64_t mul = 0;
        if (unit == "h" || unit == "hr" || unit == "hrs" || unit == "hour" || unit == "hours") mul = 3'600'000;
        else if (unit == "m" || unit == "min" || unit == "mins" || unit == "minute" || unit == "minutes") mul = 60'000;
        else if (unit == "s" || unit == "sec" || unit == "secs" || unit == "second" || unit == "seconds") mul = 1'000;
        else return std::nullopt;

        total += n * mul;
        i = k;
    }
    if (total <= 0 || total > kMax) return std::nullopt;
    return total;
}

std::optional<bool> parse_bool(std::string_view in) {
    const std::string s = to_lower(trim(in));
    if (s == "true" || s == "yes" || s == "on" || s == "1") return true;
    if (s == "false" || s == "no" || s == "off" || s == "0") return false;
    return std::nullopt;
}

std::string format_clock(int64_t ms) {
    const int64_t s = ms <= 0 ? 0 : (ms + 999) / 1000;
    if (s >= 3600) return std::format("{}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60);
    return std::format("{:02}:{:02}", s / 60, s % 60);
}

std::string format_human(int64_t ms) {
    const int64_t s = ms <= 0 ? 0 : (ms + 500) / 1000;
    if (s < 60) return std::format("{}s", s);
    const int64_t m = (s + 30) / 60;
    if (m < 60) return std::format("{}m", m);
    if (m % 60 == 0) return std::format("{}h", m / 60);
    return std::format("{}h {:02}m", m / 60, m % 60);
}

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (const unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) out += std::format("\\u{:04x}", static_cast<unsigned>(c));
                else out += static_cast<char>(c);
        }
    }
    return out;
}

std::string shell_quote(std::string_view s) {
    std::string out = "'";
    for (const char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += '\'';
    return out;
}

void replace_all(std::string& s, std::string_view from, std::string_view to) {
    if (from.empty()) return;
    for (size_t pos = 0; (pos = s.find(from, pos)) != std::string::npos; pos += to.size())
        s.replace(pos, from.size(), to);
}

int64_t now_unix() { return static_cast<int64_t>(std::time(nullptr)); }

int local_date_key(int64_t unix_seconds) {
    const std::time_t t = static_cast<std::time_t>(unix_seconds);
    std::tm tm{};
    localtime_r(&t, &tm);
    return (tm.tm_year + 1900) * 10000 + (tm.tm_mon + 1) * 100 + tm.tm_mday;
}

}  // namespace pomo
