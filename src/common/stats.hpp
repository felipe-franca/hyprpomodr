#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "util.hpp"

namespace pomo {

// One finished (completed or interrupted) phase, one line in history.tsv.
struct Record {
    int64_t start = 0;  // unix seconds
    int64_t end = 0;    // unix seconds
    std::string phase;  // focus | short_break | long_break
    int64_t planned_ms = 0;
    int64_t actual_ms = 0;
    bool completed = false;
};

struct DayTotals {
    int pomodoros = 0;    // completed focus sessions
    int interrupted = 0;  // focus sessions skipped/reset/stopped
    int64_t focus_ms = 0;
    int64_t break_ms = 0;
};

bool append_record(const Record& r);
std::vector<Record> load_records();
// Keyed by local date (yyyymmdd) of the record's end time.
std::map<int, DayTotals> totals_by_day(const std::vector<Record>& records);

std::chrono::sys_days today_local();
int day_key(std::chrono::sys_days d);
std::chrono::sys_days key_to_days(int key);

}  // namespace pomo
