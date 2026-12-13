#include "shell_session.h"

namespace pcman::win {

void GameSession::start(const StartOptions& options) {
    const GameState& s = engine_.start_new_game(&options);
    presenter_.begin();
    presenter_.set_muted(!sound_on_);
    presenter_.show(s);
    dir_ = Dir::None;
    aborted_ = false;
    final_score_ = 0;
    state_ = SessionState::Playing;
}

void GameSession::tick() {
    if (state_ != SessionState::Playing) return;
    TickInput in;
    in.dir = dir_;
    dir_ = Dir::None;  // the engine keeps a pending turn itself
    const GameState* sp;
    {
        StageTimer t(timing_, Stage::Engine);
        sp = &engine_.run_tick(in);
    }
    const GameState& s = *sp;
    presenter_.present(s);
    if (s.phase == Phase::GameOver) {
        final_score_ = s.score_points();
        state_ = SessionState::Ended;
    }
}

void GameSession::abort() {
    if (state_ != SessionState::Playing) return;
    final_score_ = engine_.state().score_points();  // read before the engine drops the game
    engine_.abort_current_game();
    presenter_.pause();
    aborted_ = true;
    state_ = SessionState::Ended;
}

void GameSession::set_sound(bool on) {
    sound_on_ = on;
    presenter_.set_muted(!sound_on_);
}

void GameSession::toggle_sound() {
    sound_on_ = !sound_on_;
    presenter_.set_muted(!sound_on_);
}

}  // namespace pcman::win
