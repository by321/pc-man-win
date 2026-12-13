// view_composer.h - turns a GameState into the 320x200 picture, incrementally.
//
// ======================================================================================================
// HOW THE PICTURE IS DRAWN AND HOW THE DIRTY RECTANGLES ARE GENERATED
// ======================================================================================================
//
// 1. The two frames
// -----------------
// The composer keeps two persistent 320x200 frames of palette indices (one byte per pixel):
//   * the display frame (`pixels()`), which the shell shows;
//   * the clean frame (`clean_pixels()`): the maze picture, the dots and pellets, and the static HUD
//     (see 3), with no sprites, digits or life icons on it. It is what a rectangle is restored from.
// `update(state)` must be called after every engine tick, in every phase.
//
// 2. Items and the scene
// ----------------------
// fill_scene(state) describes what a state shows as a "scene": an array of item slots. The state of every dot
// and pellet is kept separately (`tiles_`) and changes only when the engine reports a dot or pellet eaten (with
// its maze cell) or the pellets start or stop blinking (see 4, step 1). An item is one drawn thing: present or
// not, which image and frame, where, how many lines tall, and how it is drawn (opaque, transparent, sprite, black, XOR). Two items are equal
// only if all of that is equal, so "the item changed" means "it looks different or is somewhere else".
//
//   slots   what                                     kind
//   0       fruit, or its points popup               in-maze
//   1..5    Pac-Man, ghosts 1..4                     in-maze
//   6       points of the ghost just eaten (XOR)     in-maze
//   7       READY                                    in-maze
//   8..11   SCORE and TODAY'S HIGH SCORE labels,     static HUD   (never change during a level)
//           the two fixed zeros
//   12..21  score digits, high-score digits          dynamic HUD
//   22..33  life icons (lives - 1 of them)           dynamic HUD
//   34..41  level icons (fruit strip)                static HUD   (change only with a new level)
//
// Draw order inside the maze (later items overwrite earlier ones): fruit, then Pac-Man and ghosts 1..4
// (on the READY screen: ghosts 4 to 1, then Pac-Man), then the ghost points, then READY.
//
// 3. What lives where on the screen
// ---------------------------------
// The maze picture occupies x 52..299, y 0..199. Pac-Man and the ghosts are drawn in 16x14 boxes at
// (px + 48, py - 7); they stay inside the maze picture horizontally (x 56..296 measured), and
// vertically they leave the screen only in the tunnel, which is a single column that runs off the top
// and bottom edges (the engine gives each entity a `height`, the number of lines to draw, and the
// part above y = 0 is cut off). The HUD is outside the maze picture: the labels, digits and level
// icons at x < 52, the life icons at x >= 300. No HUD item overlaps another one or the maze picture
// (a test checks this from the layout data). Consequently:
//   * the static HUD can be treated as background and is drawn into the clean frame;
//   * the dynamic HUD never has to be redrawn because something moved, and nothing in the maze ever
//     has to be redrawn because the HUD changed.
//
// 4. Drawing, in the maze
// -----------------------
// Full redraw (the first frame, or a new level or game; the engine's level_serial counts the maze rebuilds and
// a different value from the one drawn last means one happened):
//   a. clean frame = maze picture (black outside it) + dots and pellets + static HUD;
//   b. display frame = copy of the clean frame;
//   c. every present in-maze item is drawn in draw order, then the dynamic HUD (10 digits, life icons);
//   d. dirty() = one full-screen rectangle, hud_dirty() = empty.
// Every other tick:
//   1. Dots and pellets. A dot or pellet is eaten only on a tick whose events include DotEaten or
//      PelletEaten; the event carries the maze cell, so just that tile is cleared in `tiles_` and redrawn in
//      the clean frame (nothing is scanned). An eaten dot or pellet adds no rectangle: Pac-Man's own
//      rectangle covers it: his old rectangle is restored from the clean frame, which no longer shows the dot,
//      and the columns his sprite writes cover the rest.
//      The pellets blink: when their visibility flips, each of the four pellets (their cells come from
//      game_data.json) that is still on the board is flipped and redrawn in the clean frame, and each also
//      puts its 8x8 rectangle on the dirty list.
//      This relies on update() being called after every engine tick (a missed event would leave a dot
//      in the clean frame until the next full redraw).
//   2. Changed items. Each in-maze slot whose item differs from last tick is marked "listed". Its OLD
//      rectangle (if it was present) is put on the dirty list and restored from the clean frame at once:
//      that removes everything the old item drew. Its NEW rectangle (if it is present) is only put on the
//      list: the new item is drawn over the display as it is (see 8 for why that is right). A blinking
//      pellet's 8x8 tile is restored the same way as an old rectangle, since the display still shows its
//      old state. An item that stays where it is but changes its frame (a mouth, ghost feet) adds the same
//      rectangle twice, which is harmless.
//   3. Overlap closure. An unchanged item whose rectangle overlaps a rectangle on the list may have lost
//      pixels (where that rectangle was restored) and must be drawn in order with the changed items, so it
//      is marked listed and its own rectangle is added (restored first if it is the XOR item, the ghost
//      points: drawn twice over itself it would cancel out). Then
//      anything that overlaps that rectangle is added, and so on until a pass adds nothing (an item can
//      overlap only an item that was added later, so one pass in slot order is not enough).
//   4. Draw. Every listed item is drawn once, whole, in draw order. Items that are not listed are not
//      touched: by step 3 none of them overlaps a listed rectangle. Nothing is merged, and nothing
//      is clipped to a rectangle: the pixels an item writes are exactly those of its own rectangle,
//      which is on the list.
//
// 5. Clipping at the screen edges
// -------------------------------
// Only Pac-Man and the ghosts can be partly off the screen, and only in the tunnel column. The one
// place that clips is the primitive that copies an item into a frame (it intersects the item's box
// with the screen), and add_dirty() intersects every rectangle with the screen and drops empty ones.
// So an entity on the tunnel column has its visible part restored and drawn, an entity that is
// completely off the screen (height 0) adds nothing, and every other item, which never reaches an
// edge, goes through the same code with nothing to cut off.
//
// 6. Drawing, in the HUD
// ----------------------
// The HUD items are drawn directly, one slot at a time, only when their slot changed:
//   * a score or high-score digit: the new digit is drawn over the old one (digits, including the
//     blank used for leading zeros, are opaque 8x8 images, so they overwrite what was there);
//   * a life icon that appears (a life is gained): the icon is drawn in its slot, on top of the icons
//     that are already there;
//   * a life icon that disappears (a life is lost): its box is erased to colour 0, which is what the
//     clean frame holds there. When the last life is lost the game is over and there is no icon to
//     erase.
// The labels, the fixed zeros and the level icons are drawn only in a full redraw (into the clean
// frame). There is no overlap, so none of this touches the maze, and nothing in the maze is redrawn
// because of it.
//
// 7. The rectangle lists the shell sees
// -------------------------------------
//   * dirty():     the in-maze rectangles of steps 1 to 3 (not merged, may overlap, at most kMaxDirty),
//                  or the one full-screen rectangle after a full redraw.
//   * hud_dirty(): up to three fixed boxes, one for each HUD group that changed this tick: the score
//                  digits, the high-score digits, the life icons. They overlap neither each other nor
//                  the maze, and are always empty after a full redraw (dirty() already covers it).
//   * palette_changed(): the level-clear flash switched palettes. No pixel changed but every colour did;
//                  the presenter then reports the whole screen as one rectangle.
// Both lists are emptied at the start of every update(), so they describe only that call's change.
//
// 8. Why the display frame always equals a full redraw
// -----------------------------------------------------
// Before the update the display frame equals a full redraw of the previous scene. Take any pixel p.
//   * If p is in no listed rectangle: no changed item covers it (a changed item's old and new rectangles
//     are listed), and no tile covering it changed (an eaten dot lies under Pac-Man's rectangle). Every
//     item that covers it is unchanged, so its value is unchanged.
//   * If p is in a restored rectangle (an old item rectangle, a blinking pellet, an unchanged XOR item): p now holds
//     the clean value, i.e. the maze picture and the current dots and pellets. Every item that covers p
//     overlaps the rectangle that contains p, so by the closure it is listed, and it is drawn on top of
//     the clean pixel in draw order.
//   * If p is in a listed rectangle that was not restored (the new rectangle of a changed item, or an
//     unchanged item added by the closure): every item that covers p is listed (any other one would
//     overlap the listed rectangle), so they are all drawn over p in draw order. What the display holds at p
//     can only come from items that cover p now: an item that covered p before and changed had p in its old
//     rectangle, which was restored. Drawing an item that is already there again writes the same pixels (a
//     transparent pixel, or an untouched sprite edge column, leaves a value that is already right), and the
//     last item that writes a pixel at p decides it, as in a full redraw. If none writes it, p keeps its
//     value, which is the clean one. The only draw that does not repeat is XOR, so an XOR item that is
//     unchanged but redrawn is restored first. (A changed XOR item has its old rectangle restored, and its
//     new rectangle holds no XOR pixels of it.)
//   * The HUD is separate: it overlaps nothing else, and each changed HUD slot is drawn or erased on its
//     own.
// The READY screen draws the entities in another order than play does, and with another blit mode (plain
// copies instead of sprites). The mode is part of an item, so across the switch all five entity items count as
// changed, are listed, and are drawn again in the new order; no full redraw is needed for it.
// The assumptions are (a) the layout: no HUD item overlaps another or the maze picture, (b) an entity's
// rectangle never leaves the maze picture horizontally, (c) an eaten dot lies in Pac-Man's old rectangle or under the columns his sprite writes.
// The tests check (a) and (b) directly and (c) through the next point. render_full() draws a state from
// nothing, layer by layer, with different code; the incremental result must equal it on every tick of
// every replay, clean_pixels() must equal render_background(), and a hand-made state checks the chain
// case of the overlap closure.
// ======================================================================================================
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "core_state.h"
#include "view_assets.h"

namespace pcman::view {

struct Rect {  // half-open: x0 <= x < x1, y0 <= y < y1
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool empty() const noexcept { return x1 <= x0 || y1 <= y0; }
    friend bool operator==(const Rect&, const Rect&) = default;
};

namespace detail {

enum class Blit : std::uint8_t {
    Opaque,       // every pixel is written
    Transparent,  // the image's transparent index leaves the pixel alone
    Sprite,       // the original's sprite draw: columns 1..14 of the 16-wide box are written (all
                  // values), columns 0 and 15 are left as they were
    Black,        // the box is filled with colour 0 (the original's erase of a sprite box)
    Xor           // the image is XORed onto the screen (the ghost points text)
};

// One drawn thing. A slot is either empty (present == false) or shows `frame` of `image` with its
// top-left at (x, y), `lines` lines tall (clipped sprites are shorter than the image).
struct Item {
    bool present = false;
    ImageId image = ImageId::Pacman;
    std::uint8_t frame = 0;
    Blit mode = Blit::Transparent;
    std::int16_t x = 0, y = 0, lines = 0;
    friend bool operator==(const Item&, const Item&) = default;
};

inline constexpr int kTileRows = 24, kTileCols = 29;  // maze rows 1..24, columns 1..29
inline constexpr int kLifeSlots = 12, kLevelSlots = 8;

// Slot numbers; the draw order is the slot order except for the entities (see Scene::draw_order).
enum Slot : int {
    SlotFruit = 0,
    SlotEntity0 = 1,                           // 1..5: Pac-Man, ghosts 1..4
    SlotGhostPoints = SlotEntity0 + kEntityCount,
    SlotReady,
    SlotScoreLabel, SlotScoreZero, SlotHighLabel, SlotHighZero,
    SlotScoreDigit0,                           // 5 slots
    SlotHighDigit0 = SlotScoreDigit0 + 5,      // 5 slots
    SlotLife0 = SlotHighDigit0 + 5,            // kLifeSlots
    SlotLevel0 = SlotLife0 + kLifeSlots,       // kLevelSlots
    SlotCount = SlotLevel0 + kLevelSlots
};
// The labels, the fixed zeros and the level icons never change during a level.
constexpr bool is_static_hud(int slot) noexcept {
    return (slot >= SlotScoreLabel && slot <= SlotHighZero) || slot >= SlotLevel0;
}
inline constexpr int kMazeSlots = SlotReady + 1;  // slots 0..SlotReady are drawn inside the maze

// The dots and pellets, one byte per 8x8 tile: 0 none, 1 dot, 2 power pellet, 3 pellet hidden (blink).
using Tiles = std::array<std::uint8_t, kTileRows * kTileCols>;

struct Scene {
    std::array<Item, SlotCount> items{};
    bool ready_order = false;  // the READY screen draws ghosts 4..1 and then Pac-Man
    int palette = 0;           // 0 normal, 1 level-clear flash
};

}  // namespace detail

// Dirty rectangles: see section 7 of the comment at the top of this file. In short: dirty() are the
// in-maze rectangles (old and new rectangle of every changed in-maze item, the rectangles of unchanged
// items that overlap one of those, the blinking pellets; not merged), hud_dirty() are up to three fixed
// HUD boxes, and a new level or game, or the first frame, is one full-screen
// rectangle in dirty(). palette_changed() is also per call: every pixel then has a new colour (the
// presenter reports the whole screen as one rectangle).
class Composer {
public:
    // The most dirty() can hold. In the maze there are 8 slots (the fruit or its points, Pac-Man, 4
    // ghosts, the ghost points, READY). A changed slot adds up to 2 rectangles (old and new), an
    // unchanged one at most 1, so at most 16; plus 4 blinking power pellets: 20. The limit 24 cannot
    // be reached; if it ever were, one full-screen rectangle is reported instead.
    static constexpr std::size_t kMaxDirty = 24;

    // `frame` is where the picture is drawn: kScreenW * kScreenH bytes that the caller owns and keeps alive as
    // long as the composer lives (the Windows shell passes the pixels of a DIB section, so GDI can copy
    // straight from them). The composer clears it. nullptr (tests) makes the composer allocate its own.
    explicit Composer(const Assets& assets, std::uint8_t* frame = nullptr);
    Composer(const Composer&) = delete;  // frame_ may point into own_frame_
    Composer& operator=(const Composer&) = delete;

    // Call once per engine tick (including pause phases). The first call after construction or
    // reset() redraws the whole screen.
    void update(const GameState& state);
    void reset() noexcept { have_scene_ = false; }

    const std::uint8_t* pixels() const noexcept { return frame_; }  // 320 x 200 indices
    // FOR TESTS ONLY: the clean frame (maze picture, dots, pellets, static HUD; nothing else).
    const std::uint8_t* clean_pixels() const noexcept { return clean_.data(); }
    std::span<const Rect> dirty() const noexcept { return {dirty_.data(), dirty_n_}; }
    std::span<const Rect> hud_dirty() const noexcept { return {hud_.data(), hud_n_}; }
    bool palette_changed() const noexcept { return palette_changed_; }
    int palette() const noexcept { return scenes_[static_cast<std::size_t>(cur_)].palette; }                // 0 or 1

    // FOR TESTS ONLY (the game never calls it): draws `state` from scratch into `out` (kScreenW * kScreenH
    // bytes), layer by layer, scanning every tile, with code that is separate from the incremental update.
    // It is the reference the incremental frame must equal on every tick.
    void render_full(const GameState& state, std::uint8_t* out) const;
    // FOR TESTS ONLY: draws only the maze picture, dots, pellets and static HUD of `state` into `out`
    // (the reference for the clean frame).
    void render_background(const GameState& state, std::uint8_t* out) const;

    // The three fixed HUD rectangles (score digits, high-score digits, life icons) and the maze
    // picture's rectangle. The game uses the HUD ones; maze_region() is FOR TESTS ONLY (the presenter
    // also uses it to tell the left-hand HUD boxes from the rest).
    Rect score_region() const noexcept;
    Rect high_region() const noexcept;
    Rect lives_region() const noexcept;
    Rect maze_region() const noexcept;

private:
    // Fills `sc` (all of it) with what `state` shows.
    void fill_scene(const GameState& state, detail::Scene& sc) const;
    // FOR TESTS ONLY (reached through render_full and render_background): the reference drawing, every layer,
    // scanning every tile.
    void draw_background_scan(const detail::Tiles& tiles, Rect clip, std::uint8_t* dst) const;
    void draw_region(const detail::Scene& scene, const detail::Tiles& tiles, Rect clip, std::uint8_t* dst) const;
    // The drawing the incremental update uses: the whole background (maze picture and every dot and pellet),
    // one tile of it, the static HUD, the in-maze items (only the listed ones, or all when `listed` is null),
    // the dynamic HUD.
    void draw_background(const detail::Tiles& tiles, std::uint8_t* dst) const;
    void draw_tile(const detail::Tiles& tiles, int r, int c, std::uint8_t* dst) const;
    void draw_tile_image(const detail::Tiles& tiles, int r, int c, std::uint8_t* dst) const;
    void draw_static_hud(const detail::Scene& scene, std::uint8_t* dst) const;
    void draw_maze_items(const detail::Scene& scene, const std::array<bool, detail::kMazeSlots>* listed,
                         std::uint8_t* dst) const;
    void draw_dynamic_hud(const detail::Scene& scene, std::uint8_t* dst) const;
    void restore(const Rect& r);  // copies the rectangle from the clean frame to the frame
    void erase(const Rect& r);    // fills the rectangle of the frame with colour 0
    bool add_dirty(Rect r);       // appends (no merging); false when the list is full
    bool add_restored(Rect r);    // add_dirty(), and restores the rectangle from the clean frame at once

    const Assets& assets_;
    std::uint8_t* frame_;                  // the picture: the caller's buffer, or own_frame_
    std::vector<std::uint8_t> own_frame_;  // used only when the caller gave no buffer
    std::vector<std::uint8_t> clean_;  // maze picture + dots + pellets + static HUD
    // The scene drawn last tick and the one being built; each tick they swap roles (index `cur_` is the
    // last drawn), so nothing is copied.
    std::array<detail::Scene, 2> scenes_{};
    int cur_ = 0;
    detail::Tiles tiles_{};  // the dots and pellets as drawn in the clean frame
    bool pellets_visible_ = true;
    bool have_scene_ = false;
    std::uint32_t last_serial_ = 0;  // the engine's level_serial at the last update
    std::array<Rect, kMaxDirty> dirty_{};
    std::size_t dirty_n_ = 0;
    std::array<Rect, 3> hud_{};
    std::size_t hud_n_ = 0;
    bool palette_changed_ = false;
};

}  // namespace pcman::view
