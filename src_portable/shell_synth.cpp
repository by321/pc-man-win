#include "shell_synth.h"

#include <stdexcept>

#include "json_pc.h"

namespace pcman::win {

Synth::Synth(const StepList* eat_ghost, bool speaker_filter) : eat_(eat_ghost), filter_on_(speaker_filter) { buf_.reserve(2500); }

void Synth::reset() noexcept {
    pending_ = 0;
    slot_left_ = 0;
    player_.stop();
    tone_.reset();
    filter_.reset();
}

std::span<const std::int16_t> Synth::render_tick(const GameState& s) {
    const std::size_t n = samples_in_tick(tick_++);
    buf_.assign(n, 0);

    if (eat_ != nullptr)
        for (std::size_t i = 0; i < s.events.size(); ++i)
            if (s.events[i].type == EventType::GhostEaten) ++pending_;
    if (slot_left_ == 0 && pending_ > 0) {
        --pending_;
        slot_left_ = kEatSlotTicks;
        player_.start(*eat_, true);
    }
    if (slot_left_ > 0) {
        player_.render(buf_.data(), n);
        if (--slot_left_ == 0) player_.stop();
        tone_.reset();
    } else {
        tone_.render(s.pit_divisor, buf_.data(), n);
    }
    if (filter_on_) filter_.process(buf_.data(), n);
    return {buf_.data(), buf_.size()};
}

// ---- SoundBank ------------------------------------------------------------------------------

void SoundBank::load(const GameFiles& files) {
    const pcjson::Value& doc = files.sounds;
    sounds_.clear();
    for (const auto& [name, v] : doc.at("sounds").as_object()) {
        std::vector<std::uint16_t> d;
        for (const pcjson::Value& x : v.at("divisors").as_array()) d.push_back(x.as<std::uint16_t>());
        if (d.empty()) throw std::runtime_error("sound " + name + " has no steps");
        if (v.contains("step_ticks"))
            sounds_[name] = StepList::per_ticks(std::move(d), v.at("step_ticks").as<int>());
        else if (v.contains("step_ms"))
            sounds_[name] = StepList::per_ms(std::move(d), v.at("step_ms").as_double());
        else
            throw std::runtime_error("sound " + name + " has no step length");
    }
    if (start_tune() == nullptr || eat_ghost() == nullptr) throw std::runtime_error("sounds.json lacks the start tune or the eat-ghost sound");
}

const StepList* SoundBank::find(const std::string& name) const noexcept {
    const auto it = sounds_.find(name);
    return it == sounds_.end() ? nullptr : &it->second;
}

}  // namespace pcman::win
