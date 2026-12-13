#include "view_composer.h"

#include <algorithm>

namespace pcman::view {
namespace {

using detail::Blit;
using detail::Item;
using detail::Scene;
using detail::Tiles;

constexpr int kScreenPixels = kScreenW * kScreenH;
constexpr int kFlashThreshold = 70;       // game_data.json constants
constexpr int kPelletVisibleBlink = 8;
constexpr int kFlashSteps = 7, kFlashTicks = 48;
constexpr int kDeathFrames = 17;

Rect intersect(const Rect& a, const Rect& b) noexcept {
    return {std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
}

constexpr Rect kScreen{0, 0, kScreenW, kScreenH};

Rect item_rect(const Assets& a, const Item& it) noexcept {
    const ImageInfo& ii = a.info(it.image);
    return {it.x, it.y, it.x + ii.frame_w, it.y + it.lines};
}

Item make_item(const Assets& a, ImageId img, int frame, Blit mode, int x, int y, int lines = -1) {
    Item it;
    it.present = true;
    it.image = img;
    it.frame = static_cast<std::uint8_t>(frame);
    it.mode = mode;
    it.x = static_cast<std::int16_t>(x);
    it.y = static_cast<std::int16_t>(y);
    it.lines = static_cast<std::int16_t>(lines >= 0 ? lines : a.info(img).frame_h);
    return it;
}

int log2_points(int points) noexcept {  // 200, 400, 800, 1600 -> 0..3
    int i = 0;
    for (int p = 200; p < points && i < 3; p *= 2) ++i;
    return i;
}

// What the maze shows: the state of every dot and pellet tile (the pellets blink).
void fill_tiles(const GameState& s, detail::Tiles& tiles) {
    for (int r = 0; r < detail::kTileRows; ++r) {
        for (int c = 0; c < detail::kTileCols; ++c) {
            const int code = s.cell((r + 1) * 30 + (c + 1));
            std::uint8_t t = 0;
            if (code == 2) t = 1;
            else if (code == 3) t = s.blink >= kPelletVisibleBlink ? 2 : 3;
            tiles[static_cast<std::size_t>(r * detail::kTileCols + c)] = t;
        }
    }
}

}  // namespace

Composer::Composer(const Assets& assets, std::uint8_t* frame) : assets_(assets), frame_(frame), clean_(kScreenPixels, 0) {
    if (frame_ == nullptr) {
        own_frame_.assign(kScreenPixels, 0);
        frame_ = own_frame_.data();
    } else {
        std::fill(frame_, frame_ + kScreenPixels, std::uint8_t{0});
    }
}

// ---- describing what a state shows ---------------------------------------------------------

void Composer::fill_scene(const GameState& s, Scene& sc) const {
    const Layout& L = assets_.layout();
    sc = Scene{};
    const Phase ph = s.phase;

    // Palette: the clear flash toggles it 7 times over the 48 ticks (plan 6).
    if (ph == Phase::ClearFlash) sc.palette = ((s.phase_tick * kFlashSteps) / kFlashTicks) & 1;

    // Fruit: visible, or its points popup.
    const int fx = 4 * L.fruit_x + 48, fy = 4 * L.fruit_y - 7;
    if (s.fruit_state == 2) {
        sc.items[detail::SlotFruit] = make_item(assets_, ImageId::Fruit, s.fruit_index, Blit::Sprite, fx, fy);
    } else if (s.fruit_state == 1) {
        sc.items[detail::SlotFruit] = make_item(assets_, ImageId::FruitPoints, s.fruit_index, Blit::Opaque,
                                                L.fruit_points_popup.x, L.fruit_points_popup.y);
    }

    // Entities.
    const bool ready = ph == Phase::Ready;
    const bool ghosts_gone = ph == Phase::DeathAnim || ph == Phase::ClearFlash;
    const bool pac_gone = ph == Phase::GhostEaten;
    sc.ready_order = ready;

    for (int k = 0; k < kEntityCount; ++k) {
        const Entity& e = s.entity[static_cast<std::size_t>(k)];
        const int x = e.px + 48, y = e.py - 7;
        Item& slot = sc.items[static_cast<std::size_t>(detail::SlotEntity0 + k)];
        if (k == kPacman) {
            if (pac_gone) {  // eat_ghost erases both boxes (0F9Dh) and leaves them black during the freeze
                slot = make_item(assets_, ImageId::Pacman, 0, Blit::Black, x, y, e.height);
                continue;
            }
            ImageId img = ImageId::Pacman;
            int frame = static_cast<int>(e.dir) * 4 + s.mouth_phase;
            if (ready) {
                frame = 3;  // the READY screen draws frame 3 of the up-facing set
            } else if (ph == Phase::ClearPause || ph == Phase::ClearFlash) {
                frame = 2;  // round end draws the closed disc (frame 2, up) at the old place
            } else if (ph == Phase::DeathAnim && s.phase_tick >= 2) {
                img = ImageId::Death;
                frame = std::min(s.phase_tick / 2 - 1, kDeathFrames - 1);
            }
            // The READY screen, the level-clear disc and the death frames are plain 16-pixel copies;
            // the sprite draw of a normal tick leaves the outer two columns alone.
            const bool plain = ready || img == ImageId::Death || ph == Phase::ClearPause || ph == Phase::ClearFlash;
            slot = make_item(assets_, img, frame, plain ? Blit::Opaque : Blit::Sprite, x, y, e.height);
        } else {
            if (ghosts_gone) continue;
            if (ph == Phase::GhostEaten && k == s.ghost_popup_who) {
                slot = make_item(assets_, ImageId::Pacman, 0, Blit::Black, x, y, e.height);
                continue;
            }
            ImageId img = static_cast<ImageId>(static_cast<int>(ImageId::Ghost1) + (k - 1));
            if (e.mode >= 6) img = ImageId::GhostEyes;
            else if (e.frightened())
                img = (s.fright_timer <= kFlashThreshold && s.blink >= kPelletVisibleBlink) ? ImageId::GhostFlash
                                                                                            : ImageId::GhostFrightened;
            const int feet = static_cast<int>((s.tick >> 1) & 1u);
            slot = make_item(assets_, img, static_cast<int>(e.dir) * 2 + feet, ready ? Blit::Opaque : Blit::Sprite, x, y, e.height);
        }
    }

    // Points of the ghost just eaten: at the middle of Pac-Man and the ghost (0FF9h).
    if (ph == Phase::GhostEaten && s.ghost_popup_who >= 1 && s.ghost_popup_who <= 4) {
        const Entity& p = s.entity[kPacman];
        const Entity& g = s.entity[s.ghost_popup_who];
        const int px = 48 + 4 * (((p.px >> 2) + (g.px >> 2)) >> 1);
        const int py = ((p.py + g.py) >> 1) - 3;
        const int lines = std::min(8, (p.height + g.height) >> 1);
        sc.items[detail::SlotGhostPoints] =
            make_item(assets_, ImageId::GhostPoints, log2_points(s.ghost_popup_points), Blit::Xor, px, py, lines);
    }

    if (ready)
        sc.items[detail::SlotReady] = make_item(assets_, ImageId::TextReady, 0, Blit::Opaque, L.ready.x, L.ready.y);

    // HUD.
    sc.items[detail::SlotScoreLabel] =
        make_item(assets_, ImageId::TextScore, 0, Blit::Opaque, L.score_label.x, L.score_label.y);
    sc.items[detail::SlotHighLabel] =
        make_item(assets_, ImageId::TextTodaysHighScore, 0, Blit::Opaque, L.high_label.x, L.high_label.y);
    sc.items[detail::SlotScoreZero] =
        make_item(assets_, ImageId::TextZero, 0, Blit::Opaque, L.score_zero.x, L.score_zero.y);
    sc.items[detail::SlotHighZero] =
        make_item(assets_, ImageId::TextZero, 0, Blit::Opaque, L.high_zero.x, L.high_zero.y);
    const auto digits = [&](const std::array<std::uint8_t, 5>& d, int slot0, Point at) {
        bool leading = true;
        for (int i = 0; i < 5; ++i) {
            const int v = d[static_cast<std::size_t>(i)];
            if (v != 0) leading = false;
            sc.items[static_cast<std::size_t>(slot0 + i)] =
                make_item(assets_, ImageId::Digits, leading ? 10 : v, Blit::Opaque, at.x + 8 * i, at.y);
        }
    };
    digits(s.score_digits, detail::SlotScoreDigit0, L.score_digits);
    digits(s.high_digits, detail::SlotHighDigit0, L.high_digits);

    for (int i = 0; i < std::min<int>(s.lives > 0 ? s.lives - 1 : 0, detail::kLifeSlots); ++i)
        sc.items[static_cast<std::size_t>(detail::SlotLife0 + i)] =
            make_item(assets_, ImageId::LifeIcon, 0, Blit::Opaque, L.lives_x, L.lives_first_y + L.lives_step_y * i);
    for (int i = 0; i < std::min<int>(s.level, std::min(L.level_max, detail::kLevelSlots)); ++i)
        sc.items[static_cast<std::size_t>(detail::SlotLevel0 + i)] =
            make_item(assets_, ImageId::Fruit, i, Blit::Opaque, L.level_x, L.level_first_y + L.level_step_y * i);
}

// ---- drawing -------------------------------------------------------------------------------

namespace {

void blit(const Assets& a, const Item& it, Rect clip, std::uint8_t* dst) {
    const ImageInfo& ii = a.info(it.image);
    const Rect box = intersect(intersect({it.x, it.y, it.x + ii.frame_w, it.y + it.lines}, clip), kScreen);
    if (box.empty()) return;
    const std::uint8_t* src = a.frame(it.image, it.frame);
    const int stride = a.stride();
    for (int y = box.y0; y < box.y1; ++y) {
        const std::uint8_t* srow = src + static_cast<std::ptrdiff_t>(y - it.y) * stride;
        std::uint8_t* drow = dst + static_cast<std::ptrdiff_t>(y) * kScreenW;
        for (int x = box.x0; x < box.x1; ++x) {
            const int c = x - it.x;
            const std::uint8_t v = srow[c];
            switch (it.mode) {
                case Blit::Opaque: drow[x] = v; break;
                case Blit::Transparent:
                    if (static_cast<int>(v) != ii.transparent) drow[x] = v;
                    break;
                case Blit::Sprite:
                    if (c >= 1 && c <= ii.frame_w - 2) drow[x] = v;
                    break;
                case Blit::Black: drow[x] = 0; break;
                case Blit::Xor: drow[x] = static_cast<std::uint8_t>(drow[x] ^ v); break;
            }
        }
    }
}

}  // namespace

// FOR TESTS ONLY (reached through render_full and render_background): the reference drawing. It scans every tile.
void Composer::draw_background_scan(const Tiles& tiles, Rect clip, std::uint8_t* dst) const {
    clip = intersect(clip, kScreen);
    if (clip.empty()) return;
    const Layout& L = assets_.layout();

    // 1. The maze picture; black outside it.
    const ImageInfo& bg = assets_.info(ImageId::Background);
    const std::uint8_t* bsrc = assets_.frame(ImageId::Background, 0);
    for (int y = clip.y0; y < clip.y1; ++y) {
        std::uint8_t* drow = dst + static_cast<std::ptrdiff_t>(y) * kScreenW;
        const int by = y - L.background.y;
        for (int x = clip.x0; x < clip.x1; ++x) {
            const int bx = x - L.background.x;
            drow[x] = (bx >= 0 && bx < bg.width && by >= 0 && by < bg.height)
                          ? bsrc[static_cast<std::ptrdiff_t>(by) * assets_.stride() + bx]
                          : 0;
        }
    }

    // 2. Dots and power pellets (8x8 tiles).
    for (int r = 0; r < detail::kTileRows; ++r) {
        for (int c = 0; c < detail::kTileCols; ++c) {
            const std::uint8_t t = tiles[static_cast<std::size_t>(r * detail::kTileCols + c)];
            if (t == 0) continue;
            Item it = make_item(assets_, ImageId::MazeTiles, t - 1, Blit::Transparent,
                                8 * (c + 1) + L.maze_origin_x, 8 * (r + 1) + L.maze_origin_y);
            blit(assets_, it, clip, dst);
        }
    }
}

// FOR TESTS ONLY (reached through render_full): the reference drawing of the whole picture, layer by layer.
void Composer::draw_region(const Scene& sc, const Tiles& tiles, Rect clip, std::uint8_t* dst) const {
    clip = intersect(clip, kScreen);
    if (clip.empty()) return;
    draw_background_scan(tiles, clip, dst);
    // 3. Items in draw order: fruit, entities, popups, READY, HUD.
    const auto draw_slot = [&](int slot) {
        const Item& it = sc.items[static_cast<std::size_t>(slot)];
        if (it.present) blit(assets_, it, clip, dst);
    };
    draw_slot(detail::SlotFruit);
    if (sc.ready_order) {
        for (int k = kEntityCount - 1; k >= 1; --k) draw_slot(detail::SlotEntity0 + k);
        draw_slot(detail::SlotEntity0);
    } else {
        for (int k = 0; k < kEntityCount; ++k) draw_slot(detail::SlotEntity0 + k);
    }
    for (int slot = detail::SlotGhostPoints; slot < detail::SlotCount; ++slot) draw_slot(slot);
}


// ---- the drawing used by the incremental update ------------------------------------------------

namespace {

bool overlaps(const Rect& a, const Rect& b) noexcept { return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1; }

}  // namespace

// The whole clean-frame background: black, the maze picture, then every dot and pellet. Used once per level.
void Composer::draw_background(const Tiles& tiles, std::uint8_t* dst) const {
    const Layout& L = assets_.layout();
    std::fill(dst, dst + kScreenW * kScreenH, std::uint8_t{0});
    const ImageInfo& bg = assets_.info(ImageId::Background);
    const std::uint8_t* bsrc = assets_.frame(ImageId::Background, 0);
    for (int by = 0; by < bg.height; ++by)
        std::copy_n(bsrc + static_cast<std::ptrdiff_t>(by) * assets_.stride(), bg.width,
                    dst + static_cast<std::ptrdiff_t>(L.background.y + by) * kScreenW + L.background.x);
    for (int r = 0; r < detail::kTileRows; ++r)
        for (int c = 0; c < detail::kTileCols; ++c)
            if (tiles[static_cast<std::size_t>(r * detail::kTileCols + c)] != 0) draw_tile_image(tiles, r, c, dst);
}

// Puts the dot or pellet of tile (r, c) over what is already there.
void Composer::draw_tile_image(const Tiles& tiles, int r, int c, std::uint8_t* dst) const {
    const Layout& L = assets_.layout();
    const std::uint8_t t = tiles[static_cast<std::size_t>(r * detail::kTileCols + c)];
    blit(assets_, make_item(assets_, ImageId::MazeTiles, t - 1, Blit::Transparent, 8 * (c + 1) + L.maze_origin_x,
                            8 * (r + 1) + L.maze_origin_y),
         kScreen, dst);
}

// Redraws one 8x8 tile of the clean frame: the maze picture under it, then its dot or pellet if it still has
// one. A tile lies inside the maze picture, and tiles do not overlap, so nothing else is touched.
void Composer::draw_tile(const Tiles& tiles, int r, int c, std::uint8_t* dst) const {
    const Layout& L = assets_.layout();
    const int x = 8 * (c + 1) + L.maze_origin_x, y = 8 * (r + 1) + L.maze_origin_y;
    const std::uint8_t* bsrc = assets_.frame(ImageId::Background, 0);
    for (int row = 0; row < 8; ++row)
        std::copy_n(bsrc + static_cast<std::ptrdiff_t>(y + row - L.background.y) * assets_.stride() + (x - L.background.x), 8,
                    dst + static_cast<std::ptrdiff_t>(y + row) * kScreenW + x);
    if (tiles[static_cast<std::size_t>(r * detail::kTileCols + c)] != 0) draw_tile_image(tiles, r, c, dst);
}

void Composer::draw_static_hud(const Scene& sc, std::uint8_t* dst) const {
    for (int slot = detail::SlotScoreLabel; slot < detail::SlotCount; ++slot) {
        const Item& it = sc.items[static_cast<std::size_t>(slot)];
        if (detail::is_static_hud(slot) && it.present) blit(assets_, it, kScreen, dst);
    }
}

void Composer::draw_dynamic_hud(const Scene& sc, std::uint8_t* dst) const {
    for (int slot = detail::SlotScoreLabel; slot < detail::SlotCount; ++slot) {
        const Item& it = sc.items[static_cast<std::size_t>(slot)];
        if (!detail::is_static_hud(slot) && it.present) blit(assets_, it, kScreen, dst);
    }
}

// Draws the in-maze items in draw order (fruit, Pac-Man and the ghosts, ghost points, READY). Only the listed
// ones, or all of them when `listed` is null. Every draw is clipped to the screen (see section 5 of the
// comment in view_composer.h).
void Composer::draw_maze_items(const Scene& sc, const std::array<bool, detail::kMazeSlots>* listed, std::uint8_t* dst) const {
    const auto draw_slot = [&](int slot) {
        if (listed != nullptr && !(*listed)[static_cast<std::size_t>(slot)]) return;
        const Item& it = sc.items[static_cast<std::size_t>(slot)];
        if (it.present) blit(assets_, it, kScreen, dst);
    };
    draw_slot(detail::SlotFruit);
    if (sc.ready_order) {
        for (int k = kEntityCount - 1; k >= 1; --k) draw_slot(detail::SlotEntity0 + k);
        draw_slot(detail::SlotEntity0);
    } else {
        for (int k = 0; k < kEntityCount; ++k) draw_slot(detail::SlotEntity0 + k);
    }
    draw_slot(detail::SlotGhostPoints);
    draw_slot(detail::SlotReady);
}

void Composer::erase(const Rect& r) {
    for (int y = r.y0; y < r.y1; ++y) {
        const std::ptrdiff_t row = static_cast<std::ptrdiff_t>(y) * kScreenW;
        std::fill(frame_ + row + r.x0, frame_ + row + r.x1, std::uint8_t{0});
    }
}

void Composer::restore(const Rect& r) {
    for (int y = r.y0; y < r.y1; ++y) {
        const std::ptrdiff_t row = static_cast<std::ptrdiff_t>(y) * kScreenW;
        std::copy(clean_.begin() + row + r.x0, clean_.begin() + row + r.x1, frame_ + row + r.x0);
    }
}

// FOR TESTS ONLY.
void Composer::render_full(const GameState& state, std::uint8_t* out) const {
    Scene sc;
    Tiles tiles;
    fill_scene(state, sc);
    fill_tiles(state, tiles);
    draw_region(sc, tiles, kScreen, out);
}

// FOR TESTS ONLY.
void Composer::render_background(const GameState& state, std::uint8_t* out) const {
    Scene sc;
    Tiles tiles;
    fill_scene(state, sc);
    fill_tiles(state, tiles);
    draw_background_scan(tiles, kScreen, out);
    draw_static_hud(sc, out);
}

// ---- incremental update ----------------------------------------------------------------------

bool Composer::add_dirty(Rect r) {
    r = intersect(r, kScreen);
    if (r.empty()) return true;
    if (dirty_n_ == kMaxDirty) return false;
    dirty_[dirty_n_++] = r;
    return true;
}

// Appends the rectangle (clipped to the screen) and restores it from the clean frame at once.
bool Composer::add_restored(Rect r) {
    r = intersect(r, kScreen);
    if (r.empty()) return true;
    if (!add_dirty(r)) return false;
    restore(r);
    return true;
}

namespace {
Rect unite(Rect a, const Rect& b) noexcept {
    return {std::min(a.x0, b.x0), std::min(a.y0, b.y0), std::max(a.x1, b.x1), std::max(a.y1, b.y1)};
}
}  // namespace

Rect Composer::score_region() const noexcept {
    const Layout& L = assets_.layout();
    const ImageInfo& d = assets_.info(ImageId::Digits);
    return {L.score_digits.x, L.score_digits.y, L.score_digits.x + 8 * 5, L.score_digits.y + d.frame_h};
}

Rect Composer::high_region() const noexcept {
    const Layout& L = assets_.layout();
    const ImageInfo& d = assets_.info(ImageId::Digits);
    return {L.high_digits.x, L.high_digits.y, L.high_digits.x + 8 * 5, L.high_digits.y + d.frame_h};
}

Rect Composer::lives_region() const noexcept {
    const Layout& L = assets_.layout();
    const ImageInfo& li = assets_.info(ImageId::LifeIcon);
    Rect r{L.lives_x, L.lives_first_y, L.lives_x + li.frame_w, L.lives_first_y + li.frame_h};
    const int last = L.lives_first_y + L.lives_step_y * (detail::kLifeSlots - 1);
    r = unite(r, {L.lives_x, last, L.lives_x + li.frame_w, last + li.frame_h});
    return intersect(r, kScreen);
}

Rect Composer::maze_region() const noexcept {
    const Layout& L = assets_.layout();
    const ImageInfo& bg = assets_.info(ImageId::Background);
    return {L.background.x, L.background.y, L.background.x + bg.width, L.background.y + bg.height};
}

void Composer::update(const GameState& state) {
    const Scene& prev = scenes_[static_cast<std::size_t>(cur_)];
    Scene& next = scenes_[static_cast<std::size_t>(cur_ ^ 1)];
    fill_scene(state, next);
    dirty_n_ = 0;
    hud_n_ = 0;
    palette_changed_ = false;

    // A new level or game (the engine rebuilt the maze: its level_serial changed) and the first frame redraw
    // everything. The READY screen's different draw order needs no full redraw: whatever changes across it is
    // redrawn as usual: the entities' blit mode differs there, so they all count as changed (view_composer.h, section 8).
    bool full = !have_scene_ || state.level_serial != last_serial_;
    if (!have_scene_ || next.palette != prev.palette) palette_changed_ = true;
    const bool pellets_visible = state.blink >= kPelletVisibleBlink;

    bool score_changed = false, high_changed = false, lives_changed = false;
    std::array<bool, detail::kMazeSlots> listed{};  // in-maze items that are redrawn this tick

    if (!full) {
        // 1. Dots and pellets: the clean frame follows the maze. A dot or pellet is eaten only on a tick where the
        //    engine reports it, with its maze cell, so that one tile is cleared (in `tiles_` and in the clean
        //    frame) and nothing is scanned. It adds no rectangle, because Pac-Man's covers it. The four pellets
        //    (their cells are in game_data.json) flip when the visibility flips, if they are still on the
        //    board, and each of those needs its own rectangle.
        const auto tile_rect = [&](int r, int c) {
            const Layout& L = assets_.layout();
            const int x = 8 * (c + 1) + L.maze_origin_x, y = 8 * (r + 1) + L.maze_origin_y;
            return Rect{x, y, x + 8, y + 8};
        };
        for (const Event& e : state.events) {
            if (e.type != EventType::DotEaten && e.type != EventType::PelletEaten) continue;
            const int r = e.cell_y - 1, c = e.cell_x - 1;  // the tile grid starts at maze cell (1, 1)
            std::uint8_t& t = tiles_[static_cast<std::size_t>(r * detail::kTileCols + c)];
            if (t == 0) continue;
            t = 0;
            draw_tile(tiles_, r, c, clean_.data());
        }
        if (pellets_visible != pellets_visible_) {
            const std::uint8_t shown = pellets_visible ? 2 : 3;
            for (const Point& p : assets_.layout().pellets) {  // the pellets still on the board flip
                const int r = p.y - 1, c = p.x - 1;
                std::uint8_t& t = tiles_[static_cast<std::size_t>(r * detail::kTileCols + c)];
                if ((t != 2 && t != 3) || t == shown) continue;
                t = shown;
                draw_tile(tiles_, r, c, clean_.data());
                if (!add_restored(tile_rect(r, c))) { full = true; break; }  // the display still shows the old pellet
            }
        }
        // 2. Changed items. The old rectangle (if it was present) is restored from the clean frame at once, which
        //    removes everything the old item drew. The new rectangle is only listed: its item is drawn over the
        //    display as it is. The HUD only sets flags.
        for (std::size_t i = 0; i < next.items.size() && !full; ++i) {
            if (next.items[i] == prev.items[i]) continue;
            const int slot = static_cast<int>(i);
            if (slot < detail::kMazeSlots) {
                listed[i] = true;
                if (prev.items[i].present && !add_restored(item_rect(assets_, prev.items[i]))) full = true;
                if (next.items[i].present && !add_dirty(item_rect(assets_, next.items[i]))) full = true;
            } else if (!detail::is_static_hud(slot)) {
                // Dynamic HUD (section 6 of the comment in view_composer.h): the slot is drawn or erased on its
                // own. It overlaps nothing, so this can be done now. (The static HUD never changes in a level
                // and a new level redraws everything.)
                if (slot < detail::SlotHighDigit0) score_changed = true;
                else if (slot < detail::SlotLife0) high_changed = true;
                else lives_changed = true;
                if (prev.items[i].present && !next.items[i].present) erase(item_rect(assets_, prev.items[i]));
                if (next.items[i].present) blit(assets_, next.items[i], kScreen, frame_);
            }
        }
        // 3. An unchanged item that overlaps a listed rectangle is redrawn too (it may lose pixels where the
        //    rectangle was restored, and it must be drawn in order with the changed items), and then so is
        //    anything that overlaps its rectangle. Repeat until nothing more is added (a single pass in draw order
        //    would miss an item that only overlaps one added later). An unchanged XOR item is restored first, because
        //    drawing it a second time over its own pixels would cancel it out.
        for (bool added = !full; added;) {
            added = false;
            for (int slot = 0; slot < detail::kMazeSlots; ++slot) {
                const Item& it = next.items[static_cast<std::size_t>(slot)];
                if (listed[static_cast<std::size_t>(slot)] || !it.present) continue;
                const Rect r = intersect(item_rect(assets_, it), kScreen);
                if (r.empty()) continue;
                bool hit = false;
                for (std::size_t i = 0; i < dirty_n_ && !hit; ++i) hit = overlaps(r, dirty_[i]);
                if (!hit) continue;
                if (!(it.mode == Blit::Xor ? add_restored(r) : add_dirty(r))) { full = true; added = false; break; }
                listed[static_cast<std::size_t>(slot)] = true;
                added = true;
            }
        }
    }

    cur_ ^= 1;  // `next` is now the scene that is drawn
    have_scene_ = true;
    last_serial_ = state.level_serial;
    pellets_visible_ = pellets_visible;
    const Scene& scene = scenes_[static_cast<std::size_t>(cur_)];

    if (full) {
        dirty_n_ = 0;
        dirty_[dirty_n_++] = kScreen;
        fill_tiles(state, tiles_);
        draw_background(tiles_, clean_.data());
        draw_static_hud(scene, clean_.data());
        std::copy(clean_.begin(), clean_.end(), frame_);
        draw_maze_items(scene, nullptr, frame_);
        draw_dynamic_hud(scene, frame_);
        return;
    }

    // The rectangles that needed it were restored as they were listed. Draw the listed items once, whole, in
    // draw order.
    draw_maze_items(scene, &listed, frame_);
    // The HUD slots that changed were already drawn; the shell is told which boxes to copy.
    if (score_changed) hud_[hud_n_++] = score_region();
    if (high_changed) hud_[hud_n_++] = high_region();
    if (lives_changed) hud_[hud_n_++] = lives_region();
}

}  // namespace pcman::view
