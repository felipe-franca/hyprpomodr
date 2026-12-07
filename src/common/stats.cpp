#include "stats.hpp"

#include <charconv>
#include <ctime>
#include <format>
#include <fstream>

namespace pomo {

bool append_record(const Record& r) {
    std::error_code ec;
    fs::create_directories(data_dir(), ec);
    const fs::path path = history_file();
    const bool fresh = !fs::exists(path, ec);
    std::ofstream out(path, std::ios::app);
    if (!out) return false;
    if (fresh) out << "# start\tend\tphase\tplanned_ms\tactual_ms\tcompleted\n";
    out << std::format("{}\t{}\t{}\t{}\t{}\t{}\n", r.start, r.end, r.phase, r.planned_ms, r.actual_ms,
                       r.completed ? 1 : 0);
    return static_cast<bool>(out);
}

std::vector<Record> load_records() {
    std::vector<Record> out;
    std::ifstream in(history_file());
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string_view> f;
        std::string_view rest(line);
        while (true) {
            const auto tab = rest.find('\t');
            f.push_back(rest.substr(0, tab));
            if (tab == std::string_view::npos) break;
            rest.remove_prefix(tab + 1);
        }
        if (f.size() < 6) continue;
        auto num = [](std::string_view s, int64_t& v) {
            auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
            return ec == std::errc{} && p == s.data() + s.size();
        };
        Record r;
        int64_t done = 0;
        if (!num(f[0], r.start) || !num(f[1], r.end) || !num(f[3], r.planned_ms) || !num(f[4], r.actual_ms) ||
            !num(f[5], done))
            continue;
        r.phase = std::string(f[2]);
        r.completed = done != 0;
        out.push_back(std::move(r));
    }
    return out;
}

std::map<int, DayTotals> totals_by_day(const std::vector<Record>& records) {
    std::map<int, DayTotals> days;
    for (const auto& r : records) {
        auto& d = days[local_date_key(r.end)];
        if (r.phase == "focus") {
            if (r.completed) ++d.pomodoros;
            else ++d.interrupted;
            d.focus_ms += r.actual_ms;
        } else {
            d.break_ms += r.actual_ms;
        }
    }
    return days;
}

std::chrono::sys_days today_local() {
    return key_to_days(local_date_key(now_unix()));
}

int day_key(std::chrono::sys_days d) {
    const std::chrono::year_month_day ymd{d};
    return static_cast<int>(ymd.year()) * 10000 + static_cast<int>(static_cast<unsigned>(ymd.month())) * 100 +
           static_cast<int>(static_cast<unsigned>(ymd.day()));
}

std::chrono::sys_days key_to_days(int key) {
    using namespace std::chrono;
    return sys_days{year_month_day{year{key / 10000}, month{static_cast<unsigned>(key / 100 % 100)},
                                   day{static_cast<unsigned>(key % 100)}}};
}

}  // namespace pomo
