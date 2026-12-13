// core_engine.h - the game engine: state only, no rendering, audio, GUI or Windows headers.
//
//   Engine eng;
//   eng.initialize(data_dir);                  // loads game_data.json and sounds.json; throws on error
//   const GameState& s = eng.start_new_game(); // aborts a game in progress; returns the start state
//   const GameState& s = eng.run_tick(input);  // one timer tick, in any phase
//   eng.abort_current_game();
//   eng.shutdown();
//
// Only initialize() throws (std::runtime_error with a message). The returned reference stays valid
// until the next call on the engine.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

#include "core_state.h"

namespace pcman {

struct GameFiles;  // json_pc.h

class Engine {
public:
    void initialize(const GameFiles& files);
    const GameState& start_new_game(const StartOptions* options = nullptr);
    const GameState& run_tick(TickInput input);
    void abort_current_game();
    void shutdown();

    const GameState& state() const noexcept { return st_; }

private:
    struct LevelParams {
        std::uint8_t fright_ticks = 0;
        std::uint8_t chase_weight = 0;
        std::uint16_t release_threshold = 0;
    };
    struct Tables {
        std::array<std::uint8_t, kMazeTotal> maze{};  // pristine maze, with the padding cells
        std::array<LevelParams, 12> levels{};
        std::array<Entity, kEntityCount> entity_start{};
        std::array<std::uint16_t, 8> waka_cycle{};
        std::vector<std::uint16_t> tone_rise;   // power pellet, in time order (25)
        std::vector<std::uint16_t> tone_fruit;  // fruit eaten, in time order (9)
        std::vector<std::uint16_t> tone_death;  // death animation, one note per tick (34)
        int door_scr_off = 0;                   // house door, spec 5.6
        std::array<int, kEntityCount> house_left{};   // bounce ends and re-entry slot, by ghost 1..4
        std::array<int, kEntityCount> house_right{};
        std::array<std::uint8_t, 4> ghost_digits{};   // 2, 4, 8, 16 at the hundreds digit
        std::array<std::array<std::uint8_t, 3>, 8> fruit_digits{};
        int fruit_scr_off = 0;
    };

    void begin_level();
    void begin_round();
    void enter_phase(Phase p, std::uint16_t length);
    void playing_tick(TickInput input);
    bool step_pacman();  // false when the tick must end at once (last dot eaten)
    void step_ghosts();
    int ghost_ai(int g);
    int ai_to_door(int g);
    int ai_chase_flee(int g);
    std::uint16_t rand16();
    void speed_wrap_height();
    void fruit_logic();
    bool collisions();   // true when Pac-Man was caught
    void finish_death();
    void leave_ghost_eaten();
    void add_score(int value, int digit);
    void update_high_score();
    void update_sound();
    void finish_round();
    void end_tick_with_events(bool died);

    Tables tables_{};
    std::array<std::uint16_t, 4> popup_points_{};  // points of each ghost eaten in the last tick
    std::array<std::uint8_t, 4> popup_who_{};      // which ghost (1..4) each of them was
    std::uint8_t popup_count_ = 0;
    bool death_pending_ = false;                   // a death follows the ghost-eaten freeze
    bool endless_last_life_ = false;
    GameState st_{};
    QuirkProfile profile_ = QuirkProfile::Port;
    bool ready_ = false;
};

}  // namespace pcman
