// shell_presenter.h - turns each game state into sound and a picture (palette-index frame + changed rectangles). No Windows calls.
//
// Per engine tick the shell calls present(state): the tick's samples go to the audio sink first
// (so drawing delays cannot delay the sound), then the frame composer updates the index frame.
// blit_rects() are the changed rectangles in screen pixels (0..320 x 0..200); the shell copies just
// them to the window straight from the 8-bit index frame, with palette() as the colour table.
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "view_assets.h"
#include "view_composer.h"
#include "shell_pcm.h"
#include "shell_synth.h"
#include "shell_ticker.h"

namespace pcman::win {

class Presenter {
public:
    // `speaker_filter` false gives the raw square wave (hidden --raw-sound option, for comparing).
    // `frame`: where the picture is drawn (see Composer); nullptr lets the composer allocate it.
    Presenter(const view::Assets& assets, const SoundBank& sounds, AudioSink& sink, bool speaker_filter = true,
              std::uint8_t* frame = nullptr);

    // Starts a new game's picture (black until show()). Clears the sound state.
    void begin();

    // Video only (the first frame of a game, before any tick).
    void show(const GameState& state);
    // Audio, then video, for the tick that produced `state`.
    void present(const GameState& state);

    // Optional stage timing (hidden --tick-report): present() times Sound and Compose into
    // `stats`. nullptr (the default) turns it off. The first frame (show) is never timed.
    void set_timing(PhaseStats* stats) noexcept { timing_ = stats; }

    void pause();                 // flush queued audio, forget playing effects
    // Sound off: present() builds no samples and submits nothing (no silence is queued either);
    // the queued audio is dropped when the sound goes off. Sound on: the sound starts again with
    // the next tick.
    void set_muted(bool muted);
    bool muted() const noexcept { return muted_; }

    // The picture: kScreenW x kScreenH palette indices, one byte each, top-down, no padding (the row
    // length 320 is a multiple of 4, so it is a valid 8-bit DIB as it stands). The pointer stays valid for
    // the life of the presenter; the content changes in the blit_rects() rectangles after each present().
    const std::uint8_t* pixels() const noexcept { return composer_.pixels(); }
    // The colours of those indices: the sheet's palette, or the level-clear flash palette. The whole
    // picture is a blit rectangle on the tick the palette changes; palette_id() (0 or 1) tells the
    // shell when its colour table is out of date.
    int palette_id() const noexcept { return composer_.palette(); }
    const view::Palette& palette() const { return assets_.palette(composer_.palette()); }
    // FOR TESTS ONLY.
    const view::Composer& composer() const { return composer_; }
    std::span<const view::Rect> blit_rects() const noexcept { return {rects_.data(), rects_.size()}; }

private:
    void draw(const GameState& state, PhaseStats* timing);

    PhaseStats* timing_ = nullptr;
    bool muted_ = false;
    const view::Assets& assets_;
    AudioSink& sink_;
    view::Composer composer_;
    Synth synth_;
    std::vector<view::Rect> rects_;
};

}  // namespace pcman::win
