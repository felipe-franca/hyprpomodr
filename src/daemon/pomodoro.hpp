#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include "config.hpp"
#include "stats.hpp"

namespace pomo {

enum class Phase { Focus, ShortBreak, LongBreak };
enum class Status { Ready, Running, Paused };
enum class EndReason { Completed, Skipped, Reset, Stopped };

const char* phase_id(Phase p);     // focus | short_break | long_break
const char* phase_label(Phase p);  // Focus | Short break | Long break
const char* phase_kind(Phase p);   // focus | break
const char* status_id(Status s);   // ready | running | paused
const char* reason_id(EndReason r);

struct Event {
    enum class Kind { Start, End, Pause, Resume };
    Kind kind;
    Phase phase;
    bool manual = true;  // Start: initiated by the user (not an auto-start)
    EndReason reason = EndReason::Completed;
    Phase next = Phase::Focus;  // End: the phase that follows
    bool next_started = false;  // End: the following phase started automatically
    Record record{};            // End: what to log
};

// Pure timer state machine. Time is measured with CLOCK_MONOTONIC, so a suspended
// machine also suspends the timer. State changes are reported as Events.
class Pomodoro {
public:
    using Clock = std::chrono::steady_clock;

    explicit Pomodoro(const Config& cfg);
    void set_config(const Config& cfg);
    const Config& config() const { return cfg_; }

    void start();  // start or resume
    void pause();
    void toggle();
    void skip();   // end the current phase and move to the next one
    void reset();  // restart the current phase
    void stop();   // abandon the set, back to a fresh focus phase
    void idle();   // pause because the user went idle
    void active(); // resume if paused by idle()
    void tick();   // complete the phase when its time is up

    Phase phase() const { return phase_; }
    Status status() const { return status_; }
    int cycle() const { return cycle_; }  // focus sessions completed in the current set
    int64_t duration_ms() const { return duration_ms_; }
    int64_t elapsed_ms() const;
    int64_t remaining_ms() const;
    Phase upcoming() const;  // what follows the current phase if it completes
    int64_t duration_for(Phase p) const;

    std::vector<Event> take_events();

    std::string serialize() const;
    void restore(const std::string& text);

private:
    void finish(EndReason reason);

    Config cfg_;
    Phase phase_ = Phase::Focus;
    Status status_ = Status::Ready;
    int64_t duration_ms_;
    int64_t banked_ms_ = 0;   // elapsed before the current run
    Clock::time_point run_since_{};
    int64_t wall_start_ = 0;  // unix seconds of the first start of this phase; 0 = never started
    int cycle_ = 0;
    bool idle_paused_ = false;
    std::vector<Event> events_;
};

}  // namespace pomo
