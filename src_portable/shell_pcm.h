// shell_pcm.h - turns PIT divisors into PCM samples (plan 5.2).
//
// No Windows calls (plain C++, tested on Linux). Output is 44,100 Hz, 16-bit mono, a plain square
// wave of modest amplitude. All timing is exact integer arithmetic, so nothing drifts:
//  * a game tick is 65,536 PIT counts = 65,536 / 1,193,182 s, which is not a whole number of
//    samples; samples_in_tick() hands out 2,422 or 2,423 so that after k ticks exactly
//    floor(k * 44100 * 65536 / 1193182) samples have been made;
//  * the square wave's phase is counted in PIT counts x sample rate, so a divisor d gives a period
//    of exactly d PIT counts, and the phase carries over from tick to tick and note to note.
#pragma once

#include <cstddef>
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace pcman::win {

inline constexpr std::uint32_t kSampleRate = 44100;
inline constexpr std::uint32_t kPitClockHz = 1193182;
inline constexpr std::uint32_t kPitCountsPerTick = 65536;
// One tick of samples, rounded down (2422 at 44,100 Hz; a tick is 2422 or 2423 samples). The audio
// sink queues this much silence in front of the first tick after a start, a flush or an underrun.
inline constexpr std::size_t kPrebufferSamples =
    static_cast<std::size_t>(std::uint64_t{kSampleRate} * kPitCountsPerTick / kPitClockHz);
static_assert(kPrebufferSamples > 0);
inline constexpr std::uint16_t kSilenceDivisorPcm = 2;  // PIT divisor 2 and below: no tone
inline constexpr std::int16_t kAmplitude = 6000;        // about 18% of full scale

// Samples made by game ticks 0 .. k-1 together.
constexpr std::uint64_t samples_before_tick(std::uint64_t k) noexcept {
    return k * kSampleRate * kPitCountsPerTick / kPitClockHz;
}
// Samples in game tick number `tick_index` (0-based).
constexpr std::uint32_t samples_in_tick(std::uint64_t tick_index) noexcept {
    return static_cast<std::uint32_t>(samples_before_tick(tick_index + 1) - samples_before_tick(tick_index));
}

// A square wave with a continuous phase.
class ToneRenderer {
public:
    void reset() noexcept { phase_ = 0; }
    // Writes n samples of the tone for `divisor` (silence for 2 or less, which also restarts the
    // cycle, as reloading the PIT counter does).
    void render(std::uint16_t divisor, std::int16_t* out, std::size_t n) noexcept;

private:
    std::uint64_t phase_ = 0;
};

// A list of divisors, one per step, with an exact step length of step_num / step_den samples.
struct StepList {
    std::vector<std::uint16_t> divisors;
    std::uint64_t step_num = 0, step_den = 1;

    static StepList per_ticks(std::vector<std::uint16_t> divisors, int ticks);   // each step lasts `ticks` game ticks
    static StepList per_ms(std::vector<std::uint16_t> divisors, double ms);      // each step lasts `ms` milliseconds

    std::uint64_t start_sample(std::size_t step) const noexcept { return step * step_num / step_den; }
    std::uint64_t total_samples() const noexcept { return start_sample(divisors.size()); }
};

// Plays a step list a chunk at a time. With hold_last the last note keeps sounding after the list
// ends, until stop() (the original's eat-ghost sound does this); otherwise it ends in silence.
class StepPlayer {
public:
    void start(const StepList& list, bool hold_last) noexcept;
    void stop() noexcept { state_ = State::Idle; }
    bool active() const noexcept { return state_ != State::Idle; }       // playing or holding
    bool holding() const noexcept { return state_ == State::Holding; }   // all steps done, last note held
    // Writes n samples (silence when idle) and advances.
    void render(std::int16_t* out, std::size_t n) noexcept;

private:
    enum class State : std::uint8_t { Idle, Playing, Holding };
    const StepList* list_ = nullptr;
    bool hold_ = false;
    State state_ = State::Idle;
    std::uint64_t pos_ = 0;   // samples rendered since start
    std::size_t step_ = 0;
    ToneRenderer tone_;
};

// The PC speaker's softer edges. Measured from a DOSBox recording of the start tune: the gain falls
// from 1 (below 2 kHz) through 0.88 at 4 kHz, 0.54 at 8 kHz and 0.19 at 12 kHz to about 0 at 14 kHz,
// which a moving average 71 us wide (3.15 samples: three full taps and a small one at each end) matches within 1 %. Linear phase, so only a delay
// of 2 samples; the sample count is unchanged and the state carries over from one call to the next.
class SpeakerFilter {
public:
    static constexpr std::size_t kTaps = 5;
    void process(std::int16_t* samples, std::size_t n) noexcept;  // in place
    void reset() noexcept { hist_.fill(0); }
private:
    std::array<std::int16_t, kTaps - 1> hist_{};  // the previous four input samples, newest first
};

// The whole list as one buffer (for the start window's tune).
std::vector<std::int16_t> render_steps(const StepList& list);

// ---- where rendered samples go (plan 5.2) ---------------------------------------------------
// The XAudio2 sink (src_win/xaudio_sink) implements this interface.

class AudioSink {
public:
    virtual ~AudioSink() = default;
    // One game tick's samples (44,100 Hz, 16-bit mono), in order, once per tick.
    virtual void submit(std::span<const std::int16_t> samples) = 0;
    virtual void set_muted(bool muted) = 0;  // Ctrl-S
    virtual void flush() = 0;                // drop everything queued (ESC box opened)
};

// Does nothing; used until the XAudio2 sink exists and by the tests.
class NullAudioSink final : public AudioSink {
public:
    void submit(std::span<const std::int16_t>) override {}
    void set_muted(bool) override {}
    void flush() override {}
};

}  // namespace pcman::win
