// shell_ticker.h - when the next game tick is due, and how well the ticks keep time.
//
// No Windows calls: the clock is a plain 64-bit counter passed in by the caller (the shell passes
// QueryPerformanceCounter; the tests pass a fake). A game tick is 65,536 / 1,193,182 s = 54.925 ms.
// A late tick is never made up by extra ticks. The deadlines are a fixed grid (previous deadline +
// one period), so the small lateness of every wake-up (sleep rounding, timer resolution) does not
// add up and the average interval is exactly one period. A stall longer than one period (a drag
// of the window, the ESC box) moves the grid: the next tick is due one period after the late start.
#pragma once

#include <array>
#include <cstdint>
#include <cstddef>
#include <string>

namespace pcman::win {

class TickScheduler {
public:
    explicit TickScheduler(std::int64_t clock_hz) noexcept;

    std::int64_t period() const noexcept { return period_; }  // clock counts per tick
    // The next tick is due one period after `now` (game start, or resuming after a pause).
    void restart(std::int64_t now) noexcept { next_due_ = now + period_; }
    bool due(std::int64_t now) const noexcept { return now >= next_due_; }
    // Call when a tick starts; `now` is the time it started (at or after the deadline).
    void ran(std::int64_t now) noexcept {
        next_due_ = (now - next_due_ < period_) ? next_due_ + period_ : now + period_;
    }
    std::int64_t next_due() const noexcept { return next_due_; }
    // Whole milliseconds to wait, rounded up so that we never wake early; 0 when due.
    std::uint32_t ms_until_due(std::int64_t now) const noexcept;

private:
    std::int64_t clock_hz_;
    std::int64_t period_;
    std::int64_t next_due_ = 0;
};

// Collects the start time of every tick for the hidden --tick-report option.
class TickStats {
public:
    explicit TickStats(std::int64_t clock_hz) noexcept : clock_hz_(clock_hz) {}
    void reset() noexcept { *this = TickStats(clock_hz_); }
    void tick(std::int64_t now) noexcept;
    // The next tick follows a pause (ESC box, new game): its gap is not counted as an interval.
    void mark_gap() noexcept { have_last_ = false; }
    std::uint64_t ticks() const noexcept { return count_; }
    std::uint64_t intervals() const noexcept { return intervals_; }
    double ticks_per_second() const noexcept;  // intervals per second of counted time; 0 without intervals
    double average_interval_ms() const noexcept;
    double worst_interval_ms() const noexcept;
    double best_interval_ms() const noexcept;
    std::uint64_t late_ticks() const noexcept { return late_; }  // intervals over 1.5 periods
    std::string report() const;                                    // plain text, one value per line

private:
    double ms(std::int64_t counts) const noexcept { return 1000.0 * static_cast<double>(counts) / static_cast<double>(clock_hz_); }
    std::int64_t clock_hz_;
    std::uint64_t count_ = 0, intervals_ = 0, late_ = 0;
    std::int64_t last_ = 0, sum_ = 0, worst_ = 0, best_ = 0;
    bool have_last_ = false;
};

// A local date and time, for the headers in the --tick-report file (filled in by the shell).
struct Stamp {
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
};
std::string format_stamp(const Stamp& s);  // "2026-12-08 10:29:12"

// The parts of one game tick, for the hidden --tick-report timing lines.
enum class Stage : std::uint8_t {
    Engine,   // Engine::run_tick
    Sound,    // synthesising the tick's samples and handing them to the audio sink
    Compose,  // the frame composer (palette-index frame, dirty rectangles)
    Blit,     // copying the changed rectangles to the window from the index frame (with GdiFlush, so the copy is included)
    Tick,     // the whole tick as the shell sees it: everything above, from its start to its end
    Count
};
inline constexpr std::size_t kStageCount = static_cast<std::size_t>(Stage::Count);

// How long each stage takes. The clock is a plain function (the shell passes QueryPerformanceCounter,
// the tests a fake) and `clock_hz` counts per second. Only used when --tick-report is given: the
// code that is timed holds a PhaseStats pointer that is null otherwise.
class PhaseStats {
public:
    using Clock = std::int64_t (*)();
    PhaseStats(std::int64_t clock_hz, Clock clock) noexcept : clock_hz_(clock_hz), clock_(clock) {}

    std::int64_t now() const { return clock_(); }
    void add(Stage stage, std::int64_t counts) noexcept;

    std::uint64_t count(Stage stage) const noexcept { return at(stage).n; }
    double average_us(Stage stage) const noexcept;  // 0 without samples
    double worst_us(Stage stage) const noexcept;
    double best_us(Stage stage) const noexcept;
    // Plain text, one line per stage: average, worst and best in microseconds, and the average as
    // a percentage of `tick_period_ms` (54.925 for the original's tick).
    std::string report(double tick_period_ms) const;

private:
    struct Entry { std::uint64_t n = 0; std::int64_t sum = 0, worst = 0, best = 0; };
    const Entry& at(Stage s) const noexcept { return entries_[static_cast<std::size_t>(s)]; }
    double us(std::int64_t counts) const noexcept { return 1e6 * static_cast<double>(counts) / static_cast<double>(clock_hz_); }
    std::int64_t clock_hz_;
    Clock clock_;
    std::array<Entry, kStageCount> entries_{};
};

// Times the rest of the scope into `stats` (nothing if `stats` is null).
class StageTimer {
public:
    StageTimer(PhaseStats* stats, Stage stage) : stats_(stats), stage_(stage), start_(stats ? stats->now() : 0) {}
    ~StageTimer() { if (stats_) stats_->add(stage_, stats_->now() - start_); }
    StageTimer(const StageTimer&) = delete;
    StageTimer& operator=(const StageTimer&) = delete;

private:
    PhaseStats* stats_;
    Stage stage_;
    std::int64_t start_;
};

}  // namespace pcman::win
