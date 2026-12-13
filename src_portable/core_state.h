// core_state.h - DRAFT game-state and input types for the PC-Man engine.
//
// Pure data: no behaviour beyond tiny accessors, no Windows headers, no I/O.
// Status of each field is tagged:
//   [log]   exercised by the 2,517-tick DOSBox log (spec section 1), so the replay can compare it
//   [code]  read from the code only (spec section 21), not yet checked against a run
//   [port]  added for the port (front end or tests); does not exist in the original
// Field LAYOUT is not final until reconciled with the log record layout and PCMANV2_variables.md.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace pcman {

// ---- directions and input ---------------------------------------------------------------

// Original numbering (spec 2): 0 up (y-1), 1 down (y+1), 2 left (x-1), 3 right (x+1).
// None (255) means "no direction": no key pressed, nothing pending.
enum class Dir : std::uint8_t { Up = 0, Down = 1, Left = 2, Right = 3, None = 255 };

constexpr bool is_dir(Dir d) noexcept { return static_cast<unsigned>(d) <= 3u; }  // false for None
constexpr Dir opposite(Dir d) noexcept {  // None stays None
    return is_dir(d) ? static_cast<Dir>(static_cast<unsigned>(d) ^ 1u) : Dir::None;
}
constexpr int axis(Dir d) noexcept {  // 0 vertical, 1 horizontal, -1 for None
    return is_dir(d) ? static_cast<int>(static_cast<unsigned>(d) >> 1) : -1;
}

// The only input the engine takes. `dir` is the most recent direction asked for since the
// previous call (decided: no queue). Sound (Ctrl-S), pause and abort are not engine input.
struct TickInput {
    Dir dir = Dir::None;  // None = no new key this tick
};

// ---- entities -----------------------------------------------------------------------------

inline constexpr int kPacman = 0;          // entity index
inline constexpr int kFirstGhost = 1;      // ghosts are entity 1..4, as in the original
inline constexpr int kGhostCount = 4;
inline constexpr int kEntityCount = 5;

// Ghost mode (spec 5.1): bit 0 = frightened, mode >> 1 = phase.
enum class GhostPhase : std::uint8_t { Roaming = 0, ToDoor = 1, Bouncing = 2, Eyes = 3 };

// Screen positions are in pixels, relative to the origin of the half-cell grid: a sprite whose
// logic position is (y,x) is normally drawn at (py,px) = (4*y, 4*x). The original stores a CGA
// byte offset instead (spec 2: 1ECCh + 160*y + x; 160 bytes = 4 scan lines, 1 byte = 4 pixels);
// these helpers convert both ways so the replay can compare with the log. Only ghosts inside the
// house have (py,px) different from (4*y, 4*x). Needs scr_off >= 1ECCh (always true in play).
inline constexpr int kScrOffBase = 0x1ECC;
constexpr int px_from_scr_off(int scr_off) noexcept { return 4 * ((scr_off - kScrOffBase) % 160); }
constexpr int py_from_scr_off(int scr_off) noexcept { return 4 * ((scr_off - kScrOffBase) / 160); }
constexpr int scr_off_from_px(int px, int py) noexcept { return kScrOffBase + 160 * (py / 4) + px / 4; }

// Lines of an entity's 14-line sprite that are drawn: clipped where the vertical tunnel leaves
// the screen (0..14). Same formula for all five entities (0A7Dh-0ACEh); y is after the wrap.
constexpr int draw_height(int y) noexcept {
    const int h = 207 - 4 * y;
    return h < 0 ? 0 : (h > 14 ? 14 : h);
}

// One entity record, after the original's 0x7C-byte record (PCMANV2_variables.md). Not kept here:
// the two 56-byte buffers (the composed sprite image and the saved background); they are
// rendering data and the front end rebuilds them. Coordinates are half-cells (4x4 px); y wraps 0..57.
struct Entity {
    Dir dir = Dir::Up;                 // [log] +00 direction
    std::int8_t y = 0, x = 0;          // [log] +03,+04 logic position; ghosts inside the house keep (26,38)
    std::int16_t px = 0, py = 0;       // [log] +01 scr_off, as pixels: where the sprite is drawn
    std::int16_t old_px = 0, old_py = 0;  // [log] +06 old_scr_off: where it was drawn on the previous tick
    std::uint8_t height = 0;           // [log] +08 lines to draw, 0..14 (clipped at the tunnel wrap)
    std::uint8_t old_height = 0;       // [log] +09 previous height
    std::uint8_t state = 0;            // [log] +0A speed state 0/1/2 (spec 5.2, 5.3); all five entities
    std::uint8_t mode = 0;             // [log] +0B ghosts: see above; Pac-Man stays 0

    constexpr bool frightened() const noexcept { return (mode & 1u) != 0; }
    constexpr GhostPhase ghost_phase() const noexcept { return static_cast<GhostPhase>(mode >> 1); }

    // The original's CGA offsets, derived, for comparing with the log.
    constexpr int scr_off() const noexcept { return scr_off_from_px(px, py); }
    constexpr int old_scr_off() const noexcept { return scr_off_from_px(old_px, old_py); }
};

// ---- flow ---------------------------------------------------------------------------------

// Every run_tick() call is one timer tick, whatever the phase (plan 3.3).
enum class Phase : std::uint8_t {
    Ready,       // READY! shown, 23 ticks                      [code] XT value, spec 13
    Playing,     // one game_tick per call                      [log]
    GhostEaten,  // freeze with the points popup, 9 ticks per ghost
    DeathPause,  // 10 ticks after the fatal tick
    DeathAnim,   // 34 ticks (17 frames x 2)
    ClearPause,  // 10 ticks after the last dot
    ClearFlash,  // 48 ticks, palette toggled 7 times
    GameOver     // also "no game running" (never started, or aborted); see `finished`
};

// ---- events -------------------------------------------------------------------------------

enum class EventType : std::uint8_t {
    RoundStart, DotEaten, PelletEaten, GhostEaten, FruitAppeared, FruitEaten,
    ExtraLife, Death, LevelClear, GameOver
};

struct Event {
    EventType type = EventType::RoundStart;
    std::uint8_t who = 0;          // GhostEaten: ghost 1..4. FruitAppeared/FruitEaten: fruit record 0..7
    std::uint16_t points = 0;      // DotEaten 10, PelletEaten 50, GhostEaten 200..1600, FruitEaten 150..6000
    std::uint8_t cell_x = 0;       // DotEaten/PelletEaten: the maze cell that was eaten, column 0..29
    std::uint8_t cell_y = 0;       //                       and row 0..28 (the front end clears that tile)
};

// Fixed capacity so that run_tick() cannot throw on allocation. A tick produces at most 11 events.
struct EventList {
    static constexpr std::size_t capacity = 16;
    std::array<Event, capacity> items{};
    std::uint8_t count = 0;

    constexpr void clear() noexcept { count = 0; }
    constexpr bool push(const Event& e) noexcept {  // false (and nothing stored) when full
        if (count >= capacity) return false;
        items[count++] = e;
        return true;
    }
    constexpr std::size_t size() const noexcept { return count; }
    constexpr const Event& operator[](std::size_t i) const noexcept { return items[i]; }
    constexpr const Event* begin() const noexcept { return items.data(); }
    constexpr const Event* end() const noexcept { return items.data() + count; }
};

// ---- maze ---------------------------------------------------------------------------------

// Working maze (game_data.json): 29 rows x 30 + 17 cells of row 29 = 887 cells (indices 0..886),
// plus the 30 cells before and 30 after that the original reads when an entity steps off the ends
// in the tunnel column. Cell codes: 0 wall, 1 path, 2 dot, 3 power pellet.
inline constexpr int kMazeCells = 887;
inline constexpr int kMazeBefore = 30;
inline constexpr int kMazeAfter = 30;
inline constexpr int kMazeTotal = kMazeBefore + kMazeCells + kMazeAfter;  // 947

inline constexpr std::uint16_t kSilenceDivisor = 2;  // PIT divisor 2 = no tone

// ---- the state ----------------------------------------------------------------------------

struct GameState {
    // Flow
    Phase phase = Phase::GameOver;
    // After every call, `phase` is the phase the NEXT call will run in and `phase_tick` is how many
    // ticks of it are already done (0 right after entering it). Ready 23 ticks, then Playing.
    std::uint16_t phase_tick = 0;
    std::uint16_t phase_length = 0;  // ticks the phase lasts; 0 for Playing and GameOver
    bool finished = false;           // true only when the game ended by losing the last life
    bool ended_early = false;        // the Playing tick ended in death or level clear (not logged)

    // Score: the original's five digits, most significant first; one unit = 10 points. [log]
    // The top digit never receives a carry (add_score stops one digit short), so the score wraps
    // to 0 after 9,999 units = 99,990 points: 99,990 + 10 = 0. It is always 0 in practice.
    std::array<std::uint8_t, 5> score_digits{};
    // "Today's high score": owned by the engine, starts at 0 at initialize(), tracks live, and is
    // kept across games (decided). The front end does not seed it from the saved table.
    std::array<std::uint8_t, 5> high_digits{};
    std::uint8_t lives = 0;                      // [log]
    std::uint8_t level = 0;                      // [log] 1..12
    std::uint8_t dots_left = 0;                  // [log] 230 at level start
    // Counts the maze rebuilds: begin_level() adds 1 (a new game or a new level), and nothing else changes it. The
    // front end compares it with the value it last drew and redraws everything when they differ. Not part of the
    // original; it only carries to the front end the fact that the maze was rebuilt. It is never reset, and its
    // wrap-around (after 2^32 levels) is harmless because only inequality matters.
    std::uint32_t level_serial = 0;
    std::uint16_t rng_seed = 0;                  // [log]
    std::uint8_t turn_flag = 0;                  // [log] 1 = the last ghost stepped was between cell centres

    // Counters that outlive a game (spec 18). Decided: the engine owns them and they carry across
    // games, like today's high score, in both profiles. They advance on Playing ticks only; the
    // pause phases (Ready, death, clear...) do not touch them.
    std::uint32_t tick = 0;          // [log] counts Playing ticks only; ghost feet = bit 1
    std::uint8_t blink = 14;         // [log] pellet blink counter, cycles 14..1
    std::int8_t waka_toggle = 1;     // [log] dot-pause toggle, +1 / -1
    std::uint8_t waka_step = 0;      // [code] dot-sound cycle position; advances only on ticks where
                                     // slot 0 is the highest active slot (spec 12). Not in the log.

    // Sound (spec 12). Eight effect timers; the highest active slot overrides all lower ones,
    // including the dot sound. They keep counting down during the pause phases (the sound plays
    // on while the game is held), so pit_divisor is refreshed on every call, in every phase.
    std::array<std::uint8_t, 8> sound_slots{};  // [log] ds:3271..3278
    // The PIT divisor chosen for this tick; 2 means silence. The front end plays exactly this.
    std::uint16_t pit_divisor = kSilenceDivisor;  // [port] derived from sound_slots + waka_step

    // Power pellet
    std::uint16_t fright_timer = 0;  // [log]
    std::uint8_t ghosts_eaten = 0;   // 0..4 this fright (original: eat_ghost_idx / 33)
    std::uint16_t ghost_popup_points = 0;  // [port] 200..1600 while Phase::GhostEaten, else 0
    std::uint8_t ghost_popup_who = 0;      // [port] the ghost (1..4) whose popup is showing, else 0

    // Fruit
    std::uint8_t fruit_state = 0;      // [log] 0 none, 1 points popup, 2 visible
    std::uint16_t fruit_timer = 270;   // [log] ticks left (visible or popup)
    std::uint8_t fruit_last_dots = 0;  // 230 at level start
    std::uint8_t fruit_index = 0;      // record 0..7

    // Pac-Man control
    Dir input_dir = Dir::Up;                  // [log] last accepted request; 0 at round start
    Dir pending_dir = Dir::None;              // [port] request that arrived outside Playing
    std::uint8_t mouth_phase = 0;             // 0..3; advances only when Pac-Man moves

    std::array<Entity, kEntityCount> entity{};  // 0 Pac-Man, 1..4 ghosts
    std::array<std::uint8_t, kMazeTotal> maze{};

    EventList events;  // cleared and refilled by every tick

    // -- accessors
    constexpr std::uint8_t& cell(int idx) noexcept { return maze[static_cast<std::size_t>(idx + kMazeBefore)]; }
    constexpr std::uint8_t cell(int idx) const noexcept { return maze[static_cast<std::size_t>(idx + kMazeBefore)]; }
    constexpr std::uint32_t score_points() const noexcept { return digits_to_points(score_digits); }
    constexpr std::uint32_t high_points() const noexcept { return digits_to_points(high_digits); }

    static constexpr std::uint32_t digits_to_points(const std::array<std::uint8_t, 5>& d) noexcept {
        std::uint32_t v = 0;
        for (const std::uint8_t digit : d) v = v * 10u + digit;
        return v * 10u;
    }
};

// ---- starting a game ----------------------------------------------------------------------

enum class QuirkProfile : std::uint8_t { Port, Original };  // Original = tests; Port = agreed fixes

struct StartOptions {  // for tests; the GUI passes nullptr and gets these defaults
    std::uint16_t rng_seed = 0;  // original: 0 at the start of each game
    int start_level = 1;         // 1..12
    QuirkProfile profile = QuirkProfile::Port;
    // Test only: the log was recorded with a patched COM in which a death at 1 life leaves lives
    // at 1 and the game goes on. The GUI never sets this.
    bool endless_last_life = false;
    int start_lives = 3;  // test only, 1..255: long runs without game over
};

// ---- score arithmetic ---------------------------------------------------------------------

// The original's add_score (1122h) as a pure function.
// Adds `value` to digit `digit` (0 = most significant, 4 = units of 10 points). The carry runs
// towards the top but stops after `digit` steps, so digit 0 never changes and a carry out of
// digit 1 is lost: the score wraps to 0 after 9,999 units (99,990 points).
// Returns true when the addition earns the extra life: the carry reached digit 1 and left
// digits 0 and 1 as 0 and 1 (the score first passing 10,000 points).
// Checked against the original running in the emulator (09999+1 -> 00000; 00999+1 -> 01000 + life).
constexpr bool add_to_score(std::array<std::uint8_t, 5>& digits, int value, int digit) noexcept {
    int al = value;
    int idx = digit;
    int cx = digit;
    int last_stored = digit;
    int carry = 0;
    do {
        al += digits[static_cast<std::size_t>(idx)];
        carry = 0;
        while (al >= 10) {
            al -= 10;
            ++carry;
        }
        digits[static_cast<std::size_t>(idx)] = static_cast<std::uint8_t>(al);
        last_stored = idx;
        --idx;
        al = carry;
        --cx;
    } while (cx != 0 && carry != 0);
    return last_stored == 1 && digits[0] == 0 && digits[1] == 1;
}

}  // namespace pcman
