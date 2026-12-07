#include "pomodoro.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <map>
#include <sstream>
#include <utility>

namespace pomo {

using namespace std::chrono;

const char* phase_id(Phase p) {
    switch (p) {
        case Phase::Focus: return "focus";
        case Phase::ShortBreak: return "short_break";
        case Phase::LongBreak: return "long_break";
    }
    return "focus";
}

const char* phase_label(Phase p) {
    switch (p) {
        case Phase::Focus: return "Focus";
        case Phase::ShortBreak: return "Short break";
        case Phase::LongBreak: return "Long break";
    }
    return "Focus";
}

const char* phase_kind(Phase p) { return p == Phase::Focus ? "focus" : "break"; }

const char* status_id(Status s) {
    switch (s) {
        case Status::Ready: return "ready";
        case Status::Running: return "running";
        case Status::Paused: return "paused";
    }
    return "ready";
}

const char* reason_id(EndReason r) {
    switch (r) {
        case EndReason::Completed: return "completed";
        case EndReason::Skipped: return "skipped";
        case EndReason::Reset: return "reset";
        case EndReason::Stopped: return "stopped";
    }
    return "completed";
}

Pomodoro::Pomodoro(const Config& cfg) : cfg_(cfg), duration_ms_(cfg.focus_ms) {}

void Pomodoro::set_config(const Config& cfg) {
    cfg_ = cfg;
    // A phase that has not started yet picks up the new duration; a started one keeps its own.
    if (status_ == Status::Ready && wall_start_ == 0) duration_ms_ = duration_for(phase_);
}

int64_t Pomodoro::duration_for(Phase p) const {
    switch (p) {
        case Phase::Focus: return cfg_.focus_ms;
        case Phase::ShortBreak: return cfg_.short_break_ms;
        case Phase::LongBreak: return cfg_.long_break_ms;
    }
    return cfg_.focus_ms;
}

int64_t Pomodoro::elapsed_ms() const {
    int64_t e = banked_ms_;
    if (status_ == Status::Running) e += duration_cast<milliseconds>(Clock::now() - run_since_).count();
    return e;
}

int64_t Pomodoro::remaining_ms() const { return std::max<int64_t>(0, duration_ms_ - elapsed_ms()); }

Phase Pomodoro::upcoming() const {
    if (phase_ != Phase::Focus) return Phase::Focus;
    return cycle_ + 1 >= cfg_.long_break_every ? Phase::LongBreak : Phase::ShortBreak;
}

std::vector<Event> Pomodoro::take_events() { return std::exchange(events_, {}); }

void Pomodoro::start() {
    idle_paused_ = false;
    if (status_ == Status::Running) return;
    const bool resuming = status_ == Status::Paused;
    status_ = Status::Running;
    run_since_ = Clock::now();
    if (wall_start_ == 0) wall_start_ = now_unix();
    events_.push_back({.kind = resuming ? Event::Kind::Resume : Event::Kind::Start, .phase = phase_});
}

void Pomodoro::pause() {
    idle_paused_ = false;
    if (status_ != Status::Running) return;
    banked_ms_ = elapsed_ms();
    status_ = Status::Paused;
    events_.push_back({.kind = Event::Kind::Pause, .phase = phase_});
}

void Pomodoro::toggle() {
    if (status_ == Status::Running) pause();
    else start();
}

void Pomodoro::skip() { finish(EndReason::Skipped); }
void Pomodoro::reset() { finish(EndReason::Reset); }
void Pomodoro::stop() { finish(EndReason::Stopped); }

void Pomodoro::idle() {
    if (status_ != Status::Running) return;
    pause();
    idle_paused_ = true;
}

void Pomodoro::active() {
    if (idle_paused_ && status_ == Status::Paused) start();
}

void Pomodoro::tick() {
    if (status_ == Status::Running && elapsed_ms() >= duration_ms_) finish(EndReason::Completed);
}

void Pomodoro::finish(EndReason reason) {
    const bool was_running = status_ == Status::Running;
    const int64_t elapsed = std::min(elapsed_ms(), duration_ms_);
    const Phase current = phase_;
    Phase next = Phase::Focus;
    bool run_next = false;

    switch (reason) {
        case EndReason::Completed:
            if (current == Phase::Focus) {
                ++cycle_;
                next = cycle_ >= cfg_.long_break_every ? Phase::LongBreak : Phase::ShortBreak;
                run_next = cfg_.auto_start_breaks;
            } else {
                if (current == Phase::LongBreak) cycle_ = 0;
                run_next = cfg_.auto_start_focus;
            }
            break;
        case EndReason::Skipped:
            if (current == Phase::Focus) next = cycle_ >= cfg_.long_break_every ? Phase::LongBreak : Phase::ShortBreak;
            else if (current == Phase::LongBreak) cycle_ = 0;
            run_next = was_running;
            break;
        case EndReason::Reset:
            next = current;
            break;
        case EndReason::Stopped:
            cycle_ = 0;
            break;
    }

    if (wall_start_ != 0) {
        Event e{.kind = Event::Kind::End,
                .phase = current,
                .manual = reason != EndReason::Completed,
                .reason = reason,
                .next = next,
                .next_started = run_next};
        e.record = Record{.start = wall_start_,
                          .end = now_unix(),
                          .phase = phase_id(current),
                          .planned_ms = duration_ms_,
                          .actual_ms = elapsed,
                          .completed = reason == EndReason::Completed};
        events_.push_back(std::move(e));
    }

    phase_ = next;
    status_ = Status::Ready;
    banked_ms_ = 0;
    wall_start_ = 0;
    idle_paused_ = false;
    duration_ms_ = duration_for(next);

    if (run_next) {
        status_ = Status::Running;
        run_since_ = Clock::now();
        wall_start_ = now_unix();
        events_.push_back({.kind = Event::Kind::Start, .phase = next, .manual = reason == EndReason::Skipped});
    }
}

std::string Pomodoro::serialize() const {
    return std::format("phase={}\nstatus={}\nduration_ms={}\nelapsed_ms={}\ncycle={}\nwall_start={}\n",
                       phase_id(phase_), status_id(status_), duration_ms_, elapsed_ms(), cycle_, wall_start_);
}

void Pomodoro::restore(const std::string& text) {
    std::map<std::string, std::string> kv;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        const auto eq = line.find('=');
        if (eq != std::string::npos) kv[line.substr(0, eq)] = line.substr(eq + 1);
    }
    auto num = [&](const char* key) -> int64_t {
        int64_t v = 0;
        const std::string& s = kv[key];
        std::from_chars(s.data(), s.data() + s.size(), v);
        return v;
    };

    const std::string& ph = kv["phase"];
    phase_ = ph == "short_break" ? Phase::ShortBreak : ph == "long_break" ? Phase::LongBreak : Phase::Focus;
    cycle_ = static_cast<int>(std::clamp<int64_t>(num("cycle"), 0, 1000));
    wall_start_ = num("wall_start");
    const int64_t elapsed = num("elapsed_ms");
    const int64_t duration = num("duration_ms");
    duration_ms_ = duration > 0 ? duration : duration_for(phase_);
    idle_paused_ = false;

    // A phase in progress comes back paused: never resume silently after a restart.
    if (wall_start_ != 0 && elapsed > 0) {
        banked_ms_ = std::min(elapsed, duration_ms_);
        status_ = Status::Paused;
    } else {
        banked_ms_ = 0;
        wall_start_ = 0;
        status_ = Status::Ready;
        duration_ms_ = duration_for(phase_);
    }
}

}  // namespace pomo
