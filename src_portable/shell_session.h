// shell_session.h - one game from New Game to its end. No Windows calls.
//
// Holds the flow logic the shell would otherwise need: the latest requested direction, one tick
// (engine, then sound, then picture), pause, sound on/off, abort, and the final score. The shell
// decides when to call tick() (see TickScheduler) and does the Windows parts (keys, painting).
#pragma once

#include <cstdint>

#include "core_engine.h"
#include "shell_presenter.h"

namespace pcman::win {

enum class SessionState : std::uint8_t { Idle, Playing, Ended };

class GameSession {
public:
    GameSession(Engine& engine, Presenter& presenter) : engine_(engine), presenter_(presenter) {}

    // Starts a new game and draws its first frame.
    void start(const StartOptions& options);

    // The latest direction requested since the last tick (the engine keeps it until it can turn).
    void set_direction(Dir d) noexcept { dir_ = d; }

    // One tick: engine, sound, picture. Does nothing unless Playing. The session ends when the
    // engine reports game over.
    void tick();

    // Optional stage timing for --tick-report (nullptr = off): tick() times the engine stage and
    // passes the pointer on to the presenter (sound, compose, scale).
    void set_timing(PhaseStats* stats) noexcept { timing_ = stats; presenter_.set_timing(stats); }

    void pause() { presenter_.pause(); }   // the ESC box is opening: drop queued sound
    void abort();                          // ends the game now; the score so far is kept
    void toggle_sound();
    void set_sound(bool on);               // from the saved setting at start-up
    bool sound_on() const noexcept { return sound_on_; }

    SessionState state() const noexcept { return state_; }
    bool aborted() const noexcept { return aborted_; }
    std::uint32_t final_score() const noexcept { return final_score_; }  // points; valid when Ended

private:
    Engine& engine_;
    Presenter& presenter_;
    PhaseStats* timing_ = nullptr;
    SessionState state_ = SessionState::Idle;
    Dir dir_ = Dir::None;
    bool sound_on_ = true;
    bool aborted_ = false;
    std::uint32_t final_score_ = 0;
};

}  // namespace pcman::win
