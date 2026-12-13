// core_engine.cpp - maze, Pac-Man, ghosts (AI, house, fright), collisions, fruit, scoring,
// sound slots, and the round flow (Ready, ghost-eaten freeze, death, level clear).
//
// Everything here follows the disassembly (spec section numbers and code addresses in comments).
// Where the spec and the code disagree, the code wins and the place says so.
#include "core_engine.h"

#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <string>

#include "json_pc.h"

namespace pcman {
namespace {

constexpr int kMazeDelta[4] = {-30, 30, -1, 1};  // maze index step per direction
constexpr int kStepY[4] = {-1, 1, 0, 0};         // half-cell step per direction
constexpr int kStepX[4] = {0, 0, -1, 1};

constexpr int kReadyTicks = 23;       // spec 13 (XT values)
constexpr int kRoundEndPause = 10;
constexpr int kClearFlashTicks = 48;
constexpr int kYPeriod = 58;          // tunnel wrap, spec 2.2
constexpr int kStartDots = 230;
constexpr int kExtraLifeSlot = 3;
constexpr int kFruitSlot = 2;
constexpr int kGhostEatenTicks = 9;   // per ghost eaten, spec 13
constexpr int kDeathAnimTicks = 34;
constexpr int kPelletSlot = 1;
constexpr int kDotSlot = 0;

// Fixed places and numbers in the original's code (half-cell units: y 0..57, x 0..59).
constexpr int kHomeY = 26;             // where eyes head for: the ghost house, row and column (0C5Bh, 0D12h)
constexpr int kHomeX = 38;
constexpr int kDoorY = 25;             // a ghost that reaches the door is placed just outside it
constexpr int kDoorX = 38;
constexpr int kEyesWeight = 60;        // direction weight for eyes going home
constexpr int kTunnelX = 32;           // the tunnel column
constexpr int kTunnelFullSpeedFrom = 12;  // inside the tunnel column, full speed for y in this range
constexpr int kTunnelFullSpeedTo = 38;
constexpr int kFruitFirstDots = 170;   // fruit appears when this many dots are left, and again at the second
constexpr int kFruitSecondDots = 80;
constexpr int kFruitVisibleTicks = 135;
constexpr int kFruitPointsTicks = 60;  // how long the points show after the fruit is eaten
constexpr int kFruitGapTicks = 270;    // timer value left over when the fruit goes away (as in the original)

constexpr int d(Dir dir) noexcept { return static_cast<int>(static_cast<unsigned>(dir)); }

[[noreturn]] void bad_data(const std::string& what) {
    throw std::runtime_error("bad game data: " + what);
}

std::vector<std::uint16_t> read_divisors(const pcjson::Value& sounds, const char* name, std::size_t count) {
    const auto& arr = sounds.at("sounds").at(name).at("divisors").as_array();
    if (arr.size() != count) bad_data(std::string("sound ") + name + " has the wrong length");
    std::vector<std::uint16_t> out;
    out.reserve(count);
    for (const auto& v : arr) out.push_back(v.as<std::uint16_t>());
    return out;
}

}  // namespace

// ---- loading ----------------------------------------------------------------------------

void Engine::initialize(const GameFiles& files) {
    ready_ = false;
    Tables t;
    try {
        const pcjson::Value& gd = files.game_data;
        const pcjson::Value& sj = files.sounds;

        // Maze: 30 cells before, 29 rows of 30, 17 cells of row 29, 30 cells after.
        const auto& mz = gd.at("maze");
        std::string cells = mz.at("before").as_string();
        for (const auto& row : mz.at("rows_data").as_array()) cells += row.as_string();
        cells += mz.at("tail").as_string();
        cells += mz.at("after").as_string();
        if (cells.size() != static_cast<std::size_t>(kMazeTotal)) bad_data("maze has the wrong size");
        int dots = 0;
        for (std::size_t i = 0; i < cells.size(); ++i) {
            if (cells[i] < '0' || cells[i] > '3') bad_data("maze cell code out of range");
            t.maze[i] = static_cast<std::uint8_t>(cells[i] - '0');
            if (t.maze[i] >= 2) ++dots;
        }
        if (dots != kStartDots) bad_data("maze does not hold 230 dots and pellets");

        const auto& lv = gd.at("level_table").as_array();
        if (lv.size() != t.levels.size()) bad_data("level table must have 12 rows");
        for (std::size_t i = 0; i < lv.size(); ++i)
        {
            t.levels[i].fright_ticks = lv[i].at("fright_ticks").as<std::uint8_t>();
            t.levels[i].chase_weight = lv[i].at("chase_weight").as<std::uint8_t>();
            t.levels[i].release_threshold = lv[i].at("release_threshold").as<std::uint16_t>();
        }

        const auto& es = gd.at("entity_start").as_array();
        if (es.size() != t.entity_start.size()) bad_data("entity_start must have 5 records");
        for (std::size_t i = 0; i < es.size(); ++i) {
            Entity& e = t.entity_start[i];
            const int dir = es[i].at("dir").as<int>();
            if (dir < 0 || dir > 3) bad_data("entity direction out of range");
            e.dir = static_cast<Dir>(dir);
            e.y = es[i].at("y").as<std::int8_t>();
            e.x = es[i].at("x").as<std::int8_t>();
            const int off = es[i].at("scr_off").as<int>();
            e.px = static_cast<std::int16_t>(px_from_scr_off(off));
            e.py = static_cast<std::int16_t>(py_from_scr_off(off));
            e.old_px = e.px;
            e.old_py = e.py;
            e.height = es[i].at("height").as<std::uint8_t>();
            e.old_height = e.height;
            e.state = es[i].at("state").as<std::uint8_t>();
            e.mode = es[i].at("mode").as<std::uint8_t>();
        }

        const auto& wc = sj.at("format").at("waka_cycle").as_array();
        if (wc.size() != t.waka_cycle.size()) bad_data("waka cycle must have 8 entries");
        for (std::size_t i = 0; i < wc.size(); ++i) t.waka_cycle[i] = wc[i].as<std::uint16_t>();
        t.tone_rise = read_divisors(sj, "pellet", 25);
        t.tone_fruit = read_divisors(sj, "fruit", 9);
        t.tone_death = read_divisors(sj, "death", kDeathAnimTicks);

        const auto& house = gd.at("house");
        t.door_scr_off = house.at("door_scr_off").as<int>();
        for (const auto& gh : house.at("ghosts").as_array()) {
            const int k = gh.at("ghost").as<int>();
            if (k < 1 || k > 4) bad_data("house ghost number out of range");
            const auto ku = static_cast<std::size_t>(k);
            t.house_left[ku] = gh.at("left_scr_off").as<int>();
            t.house_right[ku] = gh.at("right_scr_off").as<int>();
            // The re-entry slot is the left end of the bounce (spec 5.6); check the file agrees.
            const int ry = gh.at("reentry_yx").at(std::size_t{0}).as<int>();
            const int rx = gh.at("reentry_yx").at(std::size_t{1}).as<int>();
            if (t.house_left[ku] != kScrOffBase + 160 * ry + rx) bad_data("house re-entry slot mismatch");
        }
        const auto& gp = gd.at("ghost_points").at("digits_at_hundreds").as_array();
        if (gp.size() != t.ghost_digits.size()) bad_data("ghost points must have 4 entries");
        for (std::size_t i = 0; i < gp.size(); ++i) t.ghost_digits[i] = gp[i].as<std::uint8_t>();

        const auto& fr = gd.at("fruit");
        t.fruit_scr_off = fr.at("position_scr_off").as<int>();
        const auto& ft = fr.at("table").as_array();
        if (ft.size() != t.fruit_digits.size()) bad_data("fruit table must have 8 entries");
        for (std::size_t i = 0; i < ft.size(); ++i)
            for (std::size_t k = 0; k < 3; ++k) t.fruit_digits[i][k] = ft[i].at("digits").at(k).as<std::uint8_t>();
    } catch (const pcjson::Error& e) {
        throw std::runtime_error(std::string("cannot load game data: ") + e.what());
    }
    tables_ = std::move(t);
    st_ = GameState{};  // counters that outlive games start here (spec 18)
    profile_ = QuirkProfile::Port;
    ready_ = true;
}

void Engine::shutdown() {
    ready_ = false;
    tables_ = Tables{};
    st_ = GameState{};
}

void Engine::abort_current_game() {
    if (!ready_) return;
    st_.phase = Phase::GameOver;
    st_.phase_tick = 0;
    st_.phase_length = 0;
    st_.pit_divisor = kSilenceDivisor;
    st_.events.clear();
}

// ---- game flow --------------------------------------------------------------------------

const GameState& Engine::start_new_game(const StartOptions* options) {
    if (!ready_) return st_;
    const StartOptions o = options != nullptr ? *options : StartOptions{};
    profile_ = o.profile;
    endless_last_life_ = o.endless_last_life;
    popup_count_ = 0;
    death_pending_ = false;

    st_.events.clear();
    st_.finished = false;
    st_.ended_early = false;
    st_.score_digits = {};
    st_.lives = static_cast<std::uint8_t>(std::clamp(o.start_lives, 1, 255));
    st_.level = static_cast<std::uint8_t>(std::clamp(o.start_level, 1, 12) - 1);  // begin_level adds 1
    st_.rng_seed = o.rng_seed;
    st_.pending_dir = Dir::None;
    st_.ghost_popup_points = 0;
    st_.ghost_popup_who = 0;
    begin_level();  // the Port profile clears the fruit state there (the one agreed fix, plan 3.4)
    begin_round();
    return st_;
}

// Level start (spec 10): maze rebuilt, dots_left 230, level + 1 (capped at 12).
void Engine::begin_level() {
    st_.maze = tables_.maze;
    st_.dots_left = static_cast<std::uint8_t>(kStartDots);
    st_.fruit_last_dots = static_cast<std::uint8_t>(kStartDots);
    st_.level = static_cast<std::uint8_t>(std::min<int>(st_.level + 1, 12));
    ++st_.level_serial;  // tells the front end that the whole maze changed
    if (profile_ == QuirkProfile::Port) st_.fruit_state = 0;
}

// Round start (spec 10): after the level start and after each death.
void Engine::begin_round() {
    st_.sound_slots = {};
    st_.fright_timer = 0;
    st_.mouth_phase = 0;
    st_.input_dir = Dir::Up;
    st_.entity = tables_.entity_start;
    st_.ghost_popup_points = 0;
    st_.ghost_popup_who = 0;
    st_.pit_divisor = kSilenceDivisor;
    Event e;
    e.type = EventType::RoundStart;
    st_.events.push(e);
    enter_phase(Phase::Ready, kReadyTicks);
}

void Engine::enter_phase(Phase p, std::uint16_t length) {
    st_.phase = p;
    st_.phase_tick = 0;
    st_.phase_length = length;
}

const GameState& Engine::run_tick(TickInput input) {
    if (!ready_) return st_;
    st_.events.clear();
    st_.ended_early = false;

    if (st_.phase != Phase::Playing && input.dir != Dir::None) st_.pending_dir = input.dir;

    switch (st_.phase) {
        case Phase::Ready:
            st_.pit_divisor = kSilenceDivisor;
            if (++st_.phase_tick >= st_.phase_length) enter_phase(Phase::Playing, 0);
            break;
        case Phase::Playing:
            playing_tick(input);
            break;
        case Phase::ClearPause:
            st_.pit_divisor = kSilenceDivisor;
            if (++st_.phase_tick >= st_.phase_length) enter_phase(Phase::ClearFlash, kClearFlashTicks);
            break;
        case Phase::ClearFlash:
            st_.pit_divisor = kSilenceDivisor;
            if (++st_.phase_tick >= st_.phase_length) {
                begin_level();
                begin_round();
            }
            break;
        case Phase::GhostEaten:  // the freeze while the points show (9 ticks per ghost)
            st_.pit_divisor = kSilenceDivisor;  // the front end plays the eat-ghost list itself
            ++st_.phase_tick;
            if (st_.phase_tick >= st_.phase_length) leave_ghost_eaten();
            else {
                const std::size_t k = std::min<std::size_t>(st_.phase_tick / kGhostEatenTicks,
                                                            static_cast<std::size_t>(popup_count_) - 1);
                st_.ghost_popup_points = popup_points_[k];
                st_.ghost_popup_who = popup_who_[k];
            }
            break;
        case Phase::DeathPause:
            st_.pit_divisor = kSilenceDivisor;
            if (++st_.phase_tick >= st_.phase_length) enter_phase(Phase::DeathAnim, kDeathAnimTicks);
            break;
        case Phase::DeathAnim:  // 17 frames, two ticks each, with the death tune
            st_.pit_divisor = tables_.tone_death[st_.phase_tick];
            if (++st_.phase_tick >= st_.phase_length) finish_death();
            break;
        case Phase::GameOver:
            break;
    }
    return st_;
}

// The round ended on the last dot.
void Engine::finish_round() {
    update_high_score();  // round_end calls update_hiscore (spec: 0686h)
    st_.ended_early = true;
    st_.pit_divisor = kSilenceDivisor;  // run_round silences the speaker
    Event e;
    e.type = EventType::LevelClear;
    st_.events.push(e);
    enter_phase(Phase::ClearPause, kRoundEndPause);
}

// The tick ended with Pac-Man caught (spec 7): same hand-over as a level clear, then the death
// animation. A ghost eaten earlier in the same tick freezes the game first.
void Engine::end_tick_with_events(bool died) {
    if (died) {
        update_high_score();  // round_end: update_hiscore
        st_.ended_early = true;
        st_.pit_divisor = kSilenceDivisor;
        Event e;
        e.type = EventType::Death;
        st_.events.push(e);
        death_pending_ = true;
    }
    if (popup_count_ > 0) {
        st_.ghost_popup_points = popup_points_[0];
        st_.ghost_popup_who = popup_who_[0];
        enter_phase(Phase::GhostEaten, static_cast<std::uint16_t>(kGhostEatenTicks * popup_count_));
    } else if (died) {
        death_pending_ = false;
        enter_phase(Phase::DeathPause, kRoundEndPause);
    }
}

void Engine::leave_ghost_eaten() {
    st_.ghost_popup_points = 0;
    st_.ghost_popup_who = 0;
    popup_count_ = 0;
    if (death_pending_) {
        death_pending_ = false;
        enter_phase(Phase::DeathPause, kRoundEndPause);
    } else {
        enter_phase(Phase::Playing, 0);
    }
}

// End of the death animation (spec 10): lives - 1; game over at 0; else the fruit is removed
// (state only; fruit_last_dots stays, so a fruit lost to a death does not come back) and the
// round starts again with the maze as it is.
void Engine::finish_death() {
    if (st_.lives == 1 && endless_last_life_) {
        // patched COM of the recording: lives never go below 1
    } else if (--st_.lives == 0) {
        st_.finished = true;
        st_.pit_divisor = kSilenceDivisor;
        Event e;
        e.type = EventType::GameOver;
        st_.events.push(e);
        enter_phase(Phase::GameOver, 0);
        return;
    }
    st_.fruit_state = 0;
    begin_round();
}

// ---- one Playing tick (spec 3) ------------------------------------------------------------

void Engine::playing_tick(TickInput input) {
    GameState& s = st_;

    // 1. tick counter.
    ++s.tick;

    // 2. fright timer; at 0 the frightened bit is cleared on ghosts 1-4.
    if (s.fright_timer != 0 && --s.fright_timer == 0)
        for (int g = kFirstGhost; g < kEntityCount; ++g)
            s.entity[static_cast<std::size_t>(g)].mode &= 0xFE;

    // 3. pellet blink counter 14..1.
    if (--s.blink == 0) s.blink = 14;

    // 4. remember where everything was drawn.
    for (Entity& e : s.entity) {
        e.old_px = e.px;
        e.old_py = e.py;
        e.old_height = e.height;
    }

    // 5. input: the most recent request (a key that arrived outside Playing applies now).
    const Dir requested = input.dir != Dir::None ? input.dir : s.pending_dir;
    s.pending_dir = Dir::None;
    if (requested != Dir::None) s.input_dir = requested;

    // 6. Pac-Man.
    if (!step_pacman()) {
        finish_round();
        return;
    }

    // 7. ghosts 4, 3, 2, 1.
    step_ghosts();

    // 8. tunnel wrap, speed state and draw height for all five entities.
    speed_wrap_height();

    // 9. sound, high score, fruit.
    update_sound();
    update_high_score();
    fruit_logic();

    // 10. collisions: Pac-Man caught, or ghosts eaten (the freeze follows this tick).
    popup_count_ = 0;
    const bool died = collisions();
    if (died || popup_count_ > 0) end_tick_with_events(died);
}

// ---- ghosts (spec 5, ghost_ai.asm) --------------------------------------------------------

std::uint16_t Engine::rand16() {  // 0DE8h: seed = seed * 98DDh + 0D5EFh
    st_.rng_seed = static_cast<std::uint16_t>(st_.rng_seed * 0x98DDu + 0xD5EFu);
    return st_.rng_seed;
}

// The per-ghost loop at 0999h, ghosts 4, 3, 2, 1.
void Engine::step_ghosts() {
    GameState& s = st_;
    for (int g = kEntityCount - 1; g >= kFirstGhost; --g) {
        Entity& e = s.entity[static_cast<std::size_t>(g)];
        if (e.state >= 2) {  // rest tick: half speed
            e.state = 1;
            continue;
        }
        Dir dir;
        if ((e.x & 1) != 0 || (e.y & 1) != 0) {  // between cell centres: keep going
            dir = e.dir;
            s.turn_flag = 1;
        } else {
            s.turn_flag = 0;
            dir = static_cast<Dir>(ghost_ai(g));
            if (dir != e.dir) {
                const Dir old = e.dir;
                e.dir = dir;
                if (e.state != 1) {  // turn penalty: lose this tick, decide again next tick
                    e.dir = old;
                    e.state = 1;
                    continue;
                }
            }
        }
        for (;;) {  // step(); eyes take a second step when the tick began on a cell centre
            const int k = d(dir);
            e.py = static_cast<std::int16_t>(e.py + 4 * kStepY[k]);
            e.px = static_cast<std::int16_t>(e.px + 4 * kStepX[k]);
            e.y = static_cast<std::int8_t>(e.y + kStepY[k]);
            e.x = static_cast<std::int8_t>(e.x + kStepX[k]);
            e.state = 0;
            if (e.mode >= 2 && e.mode < 6) {  // house ghosts move on screen only
                e.y = static_cast<std::int8_t>(e.y - kStepY[k]);
                e.x = static_cast<std::int8_t>(e.x - kStepX[k]);
            }
            if (s.turn_flag == 1 || e.mode < 6) break;
            dir = e.dir;
            s.turn_flag = 1;
        }
    }
}

// ghost_ai (0C41h): returns the direction. Phase = mode >> 1.
// It is not a pure "choose a direction" function: as in the original it also changes the ghost itself
// when a phase ends (mode, cell and pixel position: leaving the house, reaching the door, eyes arriving home).
int Engine::ghost_ai(int g) {
    Entity& e = st_.entity[static_cast<std::size_t>(g)];
    const int phase = e.mode >> 1;
    if (phase == 0) return ai_chase_flee(g);
    if (phase == 1) return ai_to_door(g);
    if (phase == 2) {  // bounce inside the house
        const std::size_t ku = static_cast<std::size_t>(g);
        int dir = d(e.dir);
        const int end = dir == 2 ? tables_.house_left[ku] : (dir == 3 ? tables_.house_right[ku] : -1);
        if (e.scr_off() == end) {
            dir ^= 1;
            if (dir == 3 && (e.mode & 1) == 0) {  // just hit the left end: roll for release
                const std::uint16_t r = rand16();
                dir = 3;
                if (r < tables_.levels[static_cast<std::size_t>(st_.level) - 1].release_threshold) {
                    e.mode = static_cast<std::uint8_t>(e.mode - 2);
                    return ai_to_door(g);
                }
            }
        }
        return dir;
    }
    // phase 3: eyes. Home reached: back into the house.
    if (e.y == kHomeY && e.x == kHomeX) {
        e.mode = static_cast<std::uint8_t>(e.mode - 2);
        const int slot = tables_.house_left[static_cast<std::size_t>(g)];
        e.px = static_cast<std::int16_t>(px_from_scr_off(slot));
        e.py = static_cast<std::int16_t>(py_from_scr_off(slot));
        if (g == 3) e.mode = static_cast<std::uint8_t>(e.mode - 2);  // ghost 3: straight to the door
        e.dir = Dir::Right;
        return 3;
    }
    return ai_chase_flee(g);
}

// Phase 1, heading for the door (0C5Bh). On arrival it changes the ghost (mode, cell), see ghost_ai.
// The spec calls the up/down choice random; in the code it is the sign of (scr_off - door), and only the arrival at the door draws a random bit.
int Engine::ai_to_door(int g) {
    Entity& e = st_.entity[static_cast<std::size_t>(g)];
    const unsigned diff = static_cast<std::uint16_t>(e.scr_off() - tables_.door_scr_off);
    if (diff == 0) {  // at the door: roaming now, placed outside the door
        e.mode = static_cast<std::uint8_t>(e.mode - 2);
        e.y = kDoorY;
        e.x = kDoorX;
        return (rand16() >> 15) & 1;
    }
    if (diff <= 0xFFE2u) return static_cast<int>((diff >> 15) & 1u);  // up or down by sign
    return 3;                                                          // on the door row, left of it
}

// Roaming (chase or flee) and eyes going home (0D12h-0DE6h).
int Engine::ai_chase_flee(int g) {
    GameState& s = st_;
    Entity& e = s.entity[static_cast<std::size_t>(g)];
    const Entity& pac = s.entity[kPacman];
    const bool eyes = e.mode >= 6;
    const int weight = eyes ? kEyesWeight : tables_.levels[static_cast<std::size_t>(s.level) - 1].chase_weight;
    const bool chase = eyes || (e.mode & 1) == 0;
    std::array<int, 4> w{1, 1, 1, 1};

    int dy = (eyes ? kHomeY : pac.y) - e.y;
    if (chase) dy = -dy;
    if (dy != 0) w[dy < 0 ? 1 : 0] = weight;
    int dx = (eyes ? kHomeX : pac.x) - e.x;
    if (chase) dx = -dx;
    if (dx != 0) w[dx < 0 ? 3 : 2] = weight;

    const int cell = (e.y >> 1) * 30 + (e.x >> 1);
    for (int k = 0; k < 4; ++k)
        if (s.cell(cell + kMazeDelta[k]) == 0) w[static_cast<std::size_t>(k)] = 0;

    const int dir = d(e.dir);
    if (e.state != 1 && !(e.x == kTunnelX && dir < 2)) w[static_cast<std::size_t>(dir)] *= 2;  // momentum
    w[static_cast<std::size_t>(dir ^ 1)] = 0;                                            // no reversing

    int sum = 0;
    for (const int v : w) sum += v;
    const long long t = (static_cast<long long>(rand16()) * sum) >> 16;
    long long acc = t;
    for (int k = 0; k < 4; ++k) {
        acc -= w[static_cast<std::size_t>(k)];
        if (acc < 0) return k;
    }
    return dir;  // all weights zero: cannot happen on this maze (the original reads past the table)
}

// Step 8 for all five entities (0A54h-0ACEh): tunnel wrap, then speed state, then draw height.
void Engine::speed_wrap_height() {
    for (Entity& e : st_.entity) {
        if (e.y < 0) {
            e.y = static_cast<std::int8_t>(e.y + kYPeriod);
            e.py = static_cast<std::int16_t>(e.py + 4 * kYPeriod);
        } else if (e.y >= kYPeriod) {
            e.y = static_cast<std::int8_t>(e.y - kYPeriod);
            e.py = static_cast<std::int16_t>(e.py - 4 * kYPeriod);
        }
        if (e.state != 1) {  // spec 5.3
            if (e.x == kTunnelX) {  // tunnel column: half speed at its ends
                e.state = 2;
                if (e.y >= kTunnelFullSpeedFrom && e.y <= kTunnelFullSpeedTo) e.state = 0;
            }
            if (e.mode != 0 && e.mode < 6) e.state = 2;  // frightened roaming, house phases
        }
        e.height = static_cast<std::uint8_t>(draw_height(e.y));
    }
}

// ---- fruit (spec 9, 0E43h) ----------------------------------------------------------------

void Engine::fruit_logic() {
    GameState& s = st_;
    if (s.fruit_state == 2 && s.entity[kPacman].scr_off() == tables_.fruit_scr_off) {  // eaten
        s.sound_slots[kFruitSlot] = 9;
        s.fruit_state = 1;
        s.fruit_timer = kFruitPointsTicks;
        const auto& dg = tables_.fruit_digits[s.fruit_index];
        for (int i = 0; i < 3; ++i) add_score(dg[static_cast<std::size_t>(i)], 2 + i);
        Event e;
        e.type = EventType::FruitEaten;
        e.who = s.fruit_index;
        e.points = static_cast<std::uint16_t>((dg[0] * 100 + dg[1] * 10 + dg[2]) * 10);
        s.events.push(e);
        return;
    }
    if (s.fruit_state != 0) {  // visible or showing its points: count down
        if (--s.fruit_timer == 0) {
            s.fruit_state = 0;
            s.fruit_timer = kFruitGapTicks;
        }
        return;
    }
    if (s.dots_left == s.fruit_last_dots) return;
    if (s.dots_left != kFruitFirstDots && s.dots_left != kFruitSecondDots) return;
    s.fruit_last_dots = s.dots_left;
    s.fruit_state = 2;
    s.fruit_timer = kFruitVisibleTicks;
    int idx = s.level - 1;
    if (idx >= 8) idx = rand16() >> 13;  // level 9 and up: a random fruit
    s.fruit_index = static_cast<std::uint8_t>(idx);
    Event e;
    e.type = EventType::FruitAppeared;
    e.who = s.fruit_index;
    s.events.push(e);
}

// ---- collisions (spec 7, 0B7Bh): ghosts 4, 3, 2, 1 ----------------------------------------

bool Engine::collisions() {
    GameState& s = st_;
    const Entity& pac = s.entity[kPacman];
    for (int g = kEntityCount - 1; g >= kFirstGhost; --g) {
        Entity& e = s.entity[static_cast<std::size_t>(g)];
        if (e.mode >= 2) continue;  // house and eyes cannot collide
        const int dist = std::abs(e.y - pac.y) + std::abs(e.x - pac.x);
        if (dist > 2) continue;
        if (e.mode == 0) return true;  // caught: the tick ends at once
        // eat_ghost (0F9Dh): 2, 4, 8, 16 at the hundreds digit, then eyes
        const std::size_t idx = std::min<std::size_t>(s.ghosts_eaten, 3);
        add_score(tables_.ghost_digits[idx], 3);
        e.mode = 6;
        ++s.ghosts_eaten;
        const auto points = static_cast<std::uint16_t>(200u << idx);
        popup_who_[popup_count_] = static_cast<std::uint8_t>(g);
        popup_points_[popup_count_++] = points;
        Event ev;
        ev.type = EventType::GhostEaten;
        ev.who = static_cast<std::uint8_t>(g);
        ev.points = points;
        s.events.push(ev);
    }
    return false;
}

// Pac-Man's step, spec 4. Returns false when the last dot was eaten (the tick ends at once).
bool Engine::step_pacman() {
    GameState& s = st_;
    Entity& p = s.entity[kPacman];
    bool move = false;

    if ((p.x & 1) != 0 || (p.y & 1) != 0) {
        // Between cell centres: a request on the same axis (a reversal included) is taken at once.
        if (((d(p.dir) ^ d(s.input_dir)) & 2) == 0) p.dir = s.input_dir;
        move = true;
    } else {
        const int cell = (p.y >> 1) * 30 + (p.x >> 1);
        bool pause = false;
        if (s.cell(cell) > 1) {  // dot or pellet: eat it (4.2)
            const std::uint8_t what = s.cell(cell);
            add_score(1, 4);
            s.cell(cell) = 1;
            Event ev;
            ev.type = EventType::DotEaten;
            ev.points = 10;
            ev.cell_x = static_cast<std::uint8_t>(p.x >> 1);
            ev.cell_y = static_cast<std::uint8_t>(p.y >> 1);
            if (what == 3) {
                s.sound_slots[kPelletSlot] = 25;
                add_score(4, 4);
                s.ghosts_eaten = 0;
                s.fright_timer = tables_.levels[static_cast<std::size_t>(s.level) - 1].fright_ticks;
                for (int g = kFirstGhost; g < kEntityCount; ++g) {
                    Entity& gh = s.entity[static_cast<std::size_t>(g)];
                    gh.mode |= 1;
                    gh.dir = opposite(gh.dir);
                }
                ev.type = EventType::PelletEaten;
                ev.points = 50;
            }
            s.events.push(ev);
            if (--s.dots_left == 0) return false;
            s.sound_slots[kDotSlot] = 2;
            s.waka_toggle = static_cast<std::int8_t>(-s.waka_toggle);  // dot pause (4.3)
            if (s.waka_toggle <= 0) {
                ++s.sound_slots[kDotSlot];
                pause = true;
            }
        }
        if (!pause) {
            if (s.cell(cell + kMazeDelta[d(s.input_dir)]) != 0) {
                p.dir = s.input_dir;
                move = true;
            } else if (s.cell(cell + kMazeDelta[d(p.dir)]) != 0) {
                move = true;
            }
        }
    }

    if (move) {
        const int k = d(p.dir);
        p.y = static_cast<std::int8_t>(p.y + kStepY[k]);
        p.x = static_cast<std::int8_t>(p.x + kStepX[k]);
        p.py = static_cast<std::int16_t>(p.py + 4 * kStepY[k]);
        p.px = static_cast<std::int16_t>(p.px + 4 * kStepX[k]);
        s.mouth_phase = static_cast<std::uint8_t>((s.mouth_phase + 1) & 3);
    }
    return true;
}

// ---- score -------------------------------------------------------------------------------

// add_score (1122h); the arithmetic is in score.h. Extra life: lives + 1, sound slot 3.
void Engine::add_score(int value, int digit) {
    if (add_to_score(st_.score_digits, value, digit)) {
        st_.sound_slots[kExtraLifeSlot] = 24;
        ++st_.lives;
        Event e;
        e.type = EventType::ExtraLife;
        st_.events.push(e);
    }
}

// update_hiscore (1160h): the in-game high score tracks the score.
void Engine::update_high_score() {
    if (st_.score_digits > st_.high_digits) st_.high_digits = st_.score_digits;
}

// ---- sound -------------------------------------------------------------------------------

// sfx_update (1209h): every non-zero timer counts down; the highest-numbered active one decides
// the tone, indexed by its new value. Slots 0-3 are dot, pellet, fruit, extra life; 4-7 are never set.
void Engine::update_sound() {
    GameState& s = st_;
    int top = -1;
    int ah = 0;
    for (int i = 0; i < 8; ++i) {
        std::uint8_t& slot = s.sound_slots[static_cast<std::size_t>(i)];
        if (slot != 0) {
            --slot;
            ah = slot;
            top = i;
        }
    }
    std::uint16_t divisor = kSilenceDivisor;
    switch (top) {
        case 0:  // dot: step the 8-entry cycle
            s.waka_step = static_cast<std::uint8_t>((s.waka_step + 1) & 7);
            divisor = tables_.waka_cycle[s.waka_step];
            break;
        case 1:  // power pellet: rising, tone_rise[ah] is the time-reversed list
            divisor = tables_.tone_rise[tables_.tone_rise.size() - 1 - static_cast<std::size_t>(ah)];
            break;
        case 2:  // fruit: symmetric up/down
            divisor = tables_.tone_fruit[tables_.tone_fruit.size() - 1 - static_cast<std::size_t>(ah)];
            break;
        case 3:  // extra life: 400 on odd values, silence on even
            if ((ah & 1) != 0) divisor = 400;
            break;
        default:
            break;
    }
    s.pit_divisor = divisor;
}

}  // namespace pcman
