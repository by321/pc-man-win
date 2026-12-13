#include "shell_presenter.h"

namespace pcman::win {

using view::Rect;

Presenter::Presenter(const view::Assets& assets, const SoundBank& sounds, AudioSink& sink, bool speaker_filter,
                     std::uint8_t* frame)
    : assets_(assets), sink_(sink), composer_(assets, frame), synth_(sounds.eat_ghost(), speaker_filter) {
    rects_.reserve(64);
}

void Presenter::begin() {
    composer_.reset();
    synth_.reset();
    sink_.flush();
    rects_.clear();
}

void Presenter::show(const GameState& state) { draw(state, nullptr); }

void Presenter::draw(const GameState& state, PhaseStats* timing) {
    StageTimer t(timing, Stage::Compose);
    composer_.update(state);
    rects_.clear();
    if (composer_.palette_changed()) {  // every pixel has a new colour
        rects_.push_back(Rect{0, 0, view::kScreenW, view::kScreenH});
        return;
    }
    for (const Rect& r : composer_.dirty()) rects_.push_back(r);
    for (const Rect& r : composer_.hud_dirty()) rects_.push_back(r);
}

void Presenter::present(const GameState& state) {
    {
        StageTimer t(timing_, Stage::Sound);
        if (muted_) {
            synth_.skip_tick();
        } else {
            sink_.submit(synth_.render_tick(state));
        }
    }
    draw(state, timing_);
}

void Presenter::set_muted(bool muted) {
    if (muted && !muted_) {
        sink_.flush();  // nothing queued is left to play
        synth_.reset();
    }
    muted_ = muted;
    sink_.set_muted(muted);
}

void Presenter::pause() {
    sink_.flush();
    synth_.reset();
}

}  // namespace pcman::win
