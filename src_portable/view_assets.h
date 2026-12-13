// view_assets.h - the image sheet and the screen layout, loaded from data/.
//
// No Windows calls. `Assets::load()` reads sprites.bmp (an 8-bit BMP, plan 4.1), assets.json and the
// `hud` / `fruit` / `house` parts of game_data.json. Pixels are palette indices 0..255, one per byte.
// The colours are the BMP's own 256-entry palette; only the level-clear flash takes colours from
// assets.json (`palettes.cga1_flash` replaces entries 0..3 while it lasts).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace pcman {
struct GameFiles;  // json_pc.h
}

namespace pcman::view {

inline constexpr int kScreenW = 320;
inline constexpr int kScreenH = 200;

// The window shows the picture enlarged by a whole number; the Options dialog offers each of them.
inline constexpr int kMinScale = 1;
inline constexpr int kMaxScale = 4;
inline constexpr int kDefaultScale = 2;

// The images of plan 4.2 that the composer uses.
enum class ImageId : std::uint8_t {
    Pacman, LifeIcon, Ghost1, Ghost2, Ghost3, Ghost4, GhostFrightened, GhostFlash, GhostEyes,
    Death, Fruit, FruitPoints, GhostPoints, Digits, MazeTiles, Background, Logo,
    TextScore, TextTodaysHighScore, TextZero, TextReady, Count
};
inline constexpr std::size_t kImageCount = static_cast<std::size_t>(ImageId::Count);

struct Rgb { std::uint8_t r = 0, g = 0, b = 0; };
inline constexpr std::size_t kPaletteSize = 256;
using Palette = std::array<Rgb, kPaletteSize>;  // index -> colour
inline constexpr std::size_t kFlashColours = 4; // how many entries the level-clear flash replaces

struct ImageInfo {
    int x = 0, y = 0;            // top-left of frame 0 in the sheet
    int width = 0, height = 0;   // whole strip
    int frame_w = 0, frame_h = 0;
    int frames = 1;
    int transparent = -1;        // palette index treated as transparent, or -1
};

struct Point { int x = 0, y = 0; };

// Screen positions from game_data.json (`hud`, `fruit`).
struct Layout {
    Point background, score_label, score_digits, score_zero, high_label, high_digits, high_zero;
    Point ready, fruit_points_popup;
    int score_digit_count = 5;
    int lives_x = 0, lives_first_y = 0, lives_step_y = 0;      // icons for lives - 1
    int level_x = 0, level_first_y = 0, level_step_y = 0, level_max = 0;
    int maze_origin_x = 0, maze_origin_y = 0;                  // tile of (row, col) at (8*col + x, 8*row + y)
    int fruit_y = 0, fruit_x = 0;                              // half-cell position of the fruit (y, x)
    std::vector<Point> pellets;                                // the power pellets: x = maze column, y = maze row
};

class Assets {
public:
    // Throws std::runtime_error (or a pcjson::Error) with a message on a missing or bad file.
    void load(const GameFiles& files);

    const ImageInfo& info(ImageId id) const noexcept { return info_[static_cast<std::size_t>(id)]; }
    // Pointer to the top-left pixel of frame `frame` of an image inside the sheet; use stride().
    const std::uint8_t* frame(ImageId id, int frame = 0) const noexcept;
    int stride() const noexcept { return sheet_w_; }
    const Palette& palette(int which) const noexcept { return palettes_[which != 0 ? 1 : 0]; }
    const Layout& layout() const noexcept { return layout_; }

private:
    std::vector<std::uint8_t> sheet_;
    int sheet_w_ = 0, sheet_h_ = 0;
    std::array<ImageInfo, kImageCount> info_{};
    std::array<Palette, 2> palettes_{};
    Layout layout_;
};

// Decodes an uncompressed 8-bit-per-pixel BMP (bottom-up or top-down, rows padded to 4 bytes) into
// one byte per pixel, top row first, and returns its palette (the entries the file has, normally
// all 256; missing entries are black). Throws on bad data.
void decode_bmp_8bpp(const std::vector<std::uint8_t>& file, std::vector<std::uint8_t>& pixels,
                     Palette& palette, int& width, int& height);

}  // namespace pcman::view
