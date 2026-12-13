#include "shell_pcm.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace pcman::win {

void ToneRenderer::render(std::uint16_t divisor, std::int16_t* out, std::size_t n) noexcept {
    if (divisor <= kSilenceDivisorPcm) {
        std::fill(out, out + n, std::int16_t{0});
        phase_ = 0;
        return;
    }
    const std::uint64_t period = static_cast<std::uint64_t>(divisor) * kSampleRate;
    phase_ %= period;
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = phase_ * 2 < period ? kAmplitude : static_cast<std::int16_t>(-kAmplitude);
        phase_ = (phase_ + kPitClockHz) % period;
    }
}

StepList StepList::per_ticks(std::vector<std::uint16_t> d, int ticks) {
    StepList l;
    l.divisors = std::move(d);
    l.step_num = static_cast<std::uint64_t>(ticks) * kSampleRate * kPitCountsPerTick;
    l.step_den = kPitClockHz;
    return l;
}

StepList StepList::per_ms(std::vector<std::uint16_t> d, double ms) {
    StepList l;
    l.divisors = std::move(d);
    l.step_num = static_cast<std::uint64_t>(std::llround(ms * 1000.0)) * kSampleRate;  // microseconds x rate
    l.step_den = 1'000'000;
    return l;
}

void StepPlayer::start(const StepList& list, bool hold_last) noexcept {
    list_ = &list;
    hold_ = hold_last;
    pos_ = 0;
    step_ = 0;
    tone_.reset();
    state_ = list.divisors.empty() ? State::Idle : State::Playing;
}

void StepPlayer::render(std::int16_t* out, std::size_t n) noexcept {
    while (n > 0) {
        if (state_ == State::Idle) {
            std::fill(out, out + n, std::int16_t{0});
            return;
        }
        if (state_ == State::Holding) {
            tone_.render(list_->divisors.back(), out, n);
            return;
        }
        // Playing: find the step containing sample pos_ (steps can be shorter than one sample only
        // if the list is absurd; the loop handles that too).
        while (step_ + 1 < list_->divisors.size() && list_->start_sample(step_ + 1) <= pos_) ++step_;
        const std::uint64_t total = list_->total_samples();
        if (pos_ >= total) {
            state_ = hold_ ? State::Holding : State::Idle;
            continue;
        }
        const std::uint64_t step_end = (step_ + 1 < list_->divisors.size()) ? list_->start_sample(step_ + 1) : total;
        const std::size_t run = static_cast<std::size_t>(std::min<std::uint64_t>(n, step_end - pos_));
        tone_.render(list_->divisors[step_], out, run);
        out += run;
        n -= run;
        pos_ += run;
    }
}

void SpeakerFilter::process(std::int16_t* samples, std::size_t n) noexcept {
    // Integer arithmetic, weights in 16.16: three taps of 20816 and two end taps of 1544
    // (20816 / 65536 = 0.3176, 1544 / 65536 = 0.0236 against 0.3175 and 0.0238 for a 3.15 wide
    // average); together exactly 65536, so a steady level passes unchanged.
    constexpr std::int32_t kMiddle = 20816, kEnd = 1544;
    for (std::size_t i = 0; i < n; ++i) {
        const std::int32_t x0 = samples[i];
        const std::int32_t sum = kEnd * (x0 + hist_[3]) + kMiddle * (hist_[0] + hist_[1] + hist_[2]);
        hist_[3] = hist_[2];
        hist_[2] = hist_[1];
        hist_[1] = hist_[0];
        hist_[0] = samples[i];
        samples[i] = static_cast<std::int16_t>((sum + 32768) >> 16);  // |sum| < 2^31 for 16-bit input
    }
}

std::vector<std::int16_t> render_steps(const StepList& list) {
    std::vector<std::int16_t> out(static_cast<std::size_t>(list.total_samples()));
    StepPlayer p;
    p.start(list, false);
    p.render(out.data(), out.size());
    return out;
}

}  // namespace pcman::win
