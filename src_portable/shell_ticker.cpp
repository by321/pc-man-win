#include "shell_ticker.h"

#include <cstdio>

#include "shell_pcm.h"  // kPitClockHz, kPitCountsPerTick

namespace pcman::win {

TickScheduler::TickScheduler(std::int64_t clock_hz) noexcept
    : clock_hz_(clock_hz),
      // clock_hz * 65536 / 1193182, rounded to the nearest count (clock_hz up to ~1e12 fits).
      period_((clock_hz * static_cast<std::int64_t>(kPitCountsPerTick) + static_cast<std::int64_t>(kPitClockHz) / 2) /
              static_cast<std::int64_t>(kPitClockHz)) {}

std::uint32_t TickScheduler::ms_until_due(std::int64_t now) const noexcept {
    if (now >= next_due_) return 0;
    const std::int64_t counts = next_due_ - now;
    return static_cast<std::uint32_t>((counts * 1000 + clock_hz_ - 1) / clock_hz_);
}

void TickStats::tick(std::int64_t now) noexcept {
    if (have_last_) {
        const std::int64_t gap = now - last_;
        sum_ += gap;
        if (intervals_ == 0 || gap > worst_) worst_ = gap;
        if (intervals_ == 0 || gap < best_) best_ = gap;
        ++intervals_;
        const std::int64_t period = TickScheduler(clock_hz_).period();
        if (gap * 2 > period * 3) ++late_;
    }
    last_ = now;
    have_last_ = true;
    ++count_;
}

double TickStats::ticks_per_second() const noexcept {
    if (intervals_ == 0 || sum_ <= 0) return 0.0;
    return static_cast<double>(intervals_) * static_cast<double>(clock_hz_) / static_cast<double>(sum_);
}

double TickStats::average_interval_ms() const noexcept {
    return intervals_ == 0 ? 0.0 : ms(sum_) / static_cast<double>(intervals_);
}

double TickStats::worst_interval_ms() const noexcept { return intervals_ == 0 ? 0.0 : ms(worst_); }
double TickStats::best_interval_ms() const noexcept { return intervals_ == 0 ? 0.0 : ms(best_); }

std::string TickStats::report() const {
    char buf[512];
    std::snprintf(buf, sizeof buf,
                  "ticks: %llu\nticks per second: %.4f (original: 18.2065)\naverage interval ms: %.3f (original: 54.925)\n"
                  "worst interval ms: %.3f\nbest interval ms: %.3f\nlate ticks (over 1.5 periods): %llu\n",
                  static_cast<unsigned long long>(count_), ticks_per_second(), average_interval_ms(), worst_interval_ms(),
                  best_interval_ms(), static_cast<unsigned long long>(late_));
    return buf;
}

std::string format_stamp(const Stamp& s) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d:%02d", s.year, s.month, s.day, s.hour, s.minute, s.second);
    return buf;
}

void PhaseStats::add(Stage stage, std::int64_t counts) noexcept {
    Entry& e = entries_[static_cast<std::size_t>(stage)];
    if (counts < 0) counts = 0;
    if (e.n == 0 || counts > e.worst) e.worst = counts;
    if (e.n == 0 || counts < e.best) e.best = counts;
    e.sum += counts;
    ++e.n;
}

double PhaseStats::average_us(Stage stage) const noexcept {
    const Entry& e = at(stage);
    return e.n == 0 ? 0.0 : us(e.sum) / static_cast<double>(e.n);
}
double PhaseStats::worst_us(Stage stage) const noexcept { return at(stage).n == 0 ? 0.0 : us(at(stage).worst); }
double PhaseStats::best_us(Stage stage) const noexcept { return at(stage).n == 0 ? 0.0 : us(at(stage).best); }

std::string PhaseStats::report(double tick_period_ms) const {
    static constexpr const char* kNames[kStageCount] = {"engine", "sound", "compose", "blit", "whole tick"};
    std::string out = "time per stage, microseconds (average is also shown as a share of the tick):\n";
    for (std::size_t i = 0; i < kStageCount; ++i) {
        const Stage st = static_cast<Stage>(i);
        char buf[160];
        const double share = tick_period_ms > 0.0 ? 100.0 * average_us(st) / (tick_period_ms * 1000.0) : 0.0;
        std::snprintf(buf, sizeof buf, "%-10s n=%llu  average %.3g (%.3f%%)  worst %.3g  best %.3g\n", kNames[i],
                      static_cast<unsigned long long>(count(st)), average_us(st), share, worst_us(st), best_us(st));
        out += buf;
    }
    return out;
}

}  // namespace pcman::win
