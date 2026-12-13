// shell_synth.h - the per-tick sound director (plan 5.2). No Windows calls.
//
// Call render_tick() once after every engine tick, in every phase, with the state that tick
// returned. It returns that tick's PCM samples (samples_in_tick() of them, so the stream stays in
// step with the tick count). What plays:
//  * normally, the tone of state.pit_divisor (dot, pellet, fruit, extra-life and death sounds all
//    reach the port that way);
//  * after a GhostEaten event, the eat-ghost step list instead, for 9 ticks per ghost (the freeze),
//    the last note held until the slot ends. Two ghosts in one tick play two slots one after the
//    other.
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <vector>

#include "core_state.h"
#include "shell_pcm.h"

namespace pcman {
struct GameFiles;  // json_pc.h
}

namespace pcman::win {

// The sounds of data/sounds.json as step lists.
class SoundBank {
public:
    // Throws std::runtime_error / pcjson::Error with a message on a missing or bad file.
    void load(const GameFiles& files);

    const StepList* find(const std::string& name) const noexcept;
    const StepList* start_tune() const noexcept { return find("start_tune"); }
    const StepList* eat_ghost() const noexcept { return find("eat_ghost"); }

private:
    std::map<std::string, StepList> sounds_;
};

class Synth {
public:
    static constexpr int kEatSlotTicks = 9;  // the engine's freeze per ghost eaten

    // `speaker_filter`: soften the edges like the PC speaker did (SpeakerFilter). The tests that
    // compare exact samples leave it off; the Presenter turns it on.
    explicit Synth(const StepList* eat_ghost = nullptr, bool speaker_filter = false);

    std::span<const std::int16_t> render_tick(const GameState& state);

    // Drops queued and playing effects and the tone phase. The tick count keeps going, so the
    // stream stays aligned. Call when a new game starts or the ESC box opens.
    void reset() noexcept;

    // A tick with the sound off: nothing is rendered (no samples, no filtering), but the tick count
    // advances so the stream stays aligned when the sound comes back, and the effects and the tone
    // phase are dropped (an effect that started while muted is not played late).
    void skip_tick() noexcept { reset(); ++tick_; }

    std::uint64_t ticks_rendered() const noexcept { return tick_; }

private:
    const StepList* eat_;
    ToneRenderer tone_;
    StepPlayer player_;
    SpeakerFilter filter_;
    bool filter_on_;
    int pending_ = 0;      // ghosts eaten whose sound has not started
    int slot_left_ = 0;    // ticks left in the current eat-ghost slot
    std::uint64_t tick_ = 0;
    std::vector<std::int16_t> buf_;
};

}  // namespace pcman::win
