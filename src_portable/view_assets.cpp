#include "view_assets.h"

#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

#include "json_pc.h"

namespace pcman::view {
namespace {

[[noreturn]] void bad(const std::string& what) { throw std::runtime_error("bad image data: " + what); }

constexpr const char* kNames[kImageCount] = {
    "pacman", "life_icon", "ghost1", "ghost2", "ghost3", "ghost4", "ghost_frightened", "ghost_flash",
    "ghost_eyes", "death", "fruit", "fruit_points", "ghost_points", "digits", "maze_tiles",
    "background", "logo", "text_score", "text_todays_high_score", "text_zero", "text_ready"};

Point point_of(const pcjson::Value& v) {
    const auto& a = v.as_array();
    if (a.size() != 2) bad("a point needs two numbers");
    return {a[0].as<int>(), a[1].as<int>()};
}

// The four colours that replace palette entries 0..3 during the level-clear flash.
std::array<Rgb, kFlashColours> flash_colours_of(const pcjson::Value& v) {
    const auto& a = v.as_array();
    if (a.size() != kFlashColours) bad("the flash palette needs four colours");
    std::array<Rgb, kFlashColours> p;
    for (std::size_t i = 0; i < kFlashColours; ++i) {
        const auto& c = a[i].as_array();
        if (c.size() != 3) bad("a colour needs three numbers");
        p[i] = {c[0].as<std::uint8_t>(), c[1].as<std::uint8_t>(), c[2].as<std::uint8_t>()};
    }
    return p;
}

std::vector<std::uint8_t> read_binary(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) bad("cannot open " + pcjson::detail::path_to_utf8(p));
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}  // namespace

void decode_bmp_8bpp(const std::vector<std::uint8_t>& f, std::vector<std::uint8_t>& pixels, Palette& palette,
                     int& width, int& height) {
    if (f.size() < 54 || f[0] != 'B' || f[1] != 'M') bad("not a BMP file");
    const auto u16 = [&](std::size_t o) { return static_cast<std::uint32_t>(f[o] | (f[o + 1] << 8)); };
    const auto u32 = [&](std::size_t o) { return u16(o) | (u16(o + 2) << 16); };
    const std::uint32_t offset = u32(10), header = u32(14);
    const auto w = static_cast<std::int32_t>(u32(18)), h = static_cast<std::int32_t>(u32(22));
    if (header < 40) bad("BMP needs a BITMAPINFOHEADER");
    if (u16(26) != 1 || u16(28) != 8 || u32(30) != 0) bad("BMP must be 8 bits per pixel and uncompressed");
    constexpr std::int32_t kMax = 16384;  // far above the real 272x329; keeps the size arithmetic safe
    if (w <= 0 || w > kMax || h == 0 || h > kMax || h < -kMax) bad("BMP size");
    const bool top_down = h < 0;
    const auto rows = static_cast<std::size_t>(top_down ? -h : h);
    const auto cols = static_cast<std::size_t>(w);
    const std::size_t stride = (cols + 3) & ~std::size_t{3};  // rows are padded to 4 bytes
    if (offset < 14 + header || offset > f.size() || f.size() - offset < stride * rows) bad("BMP pixel data ends early");
    // The palette follows the header: biClrUsed entries of B, G, R, reserved (0 means all 256).
    const std::uint32_t used = u32(46) == 0 ? static_cast<std::uint32_t>(kPaletteSize) : u32(46);
    if (used > kPaletteSize) bad("BMP palette has too many entries");
    if (offset < 14 + header + 4 * used) bad("BMP palette overlaps the pixel data");
    palette = Palette{};
    for (std::size_t i = 0; i < used; ++i) {
        const std::size_t e = 14 + header + 4 * i;
        palette[i] = {f[e + 2], f[e + 1], f[e]};
    }
    width = w;
    height = static_cast<int>(rows);
    pixels.assign(cols * rows, 0);
    for (std::size_t y = 0; y < rows; ++y) {
        const std::size_t from = offset + (top_down ? y : rows - 1 - y) * stride;  // a bottom-up file stores the last row first
        for (std::size_t x = 0; x < cols; ++x) {
            pixels[y * cols + x] = f[from + x];
        }
    }
}

void Assets::load(const GameFiles& files) {
    const std::filesystem::path& dir = files.dir;
    const pcjson::Value& aj = files.assets;
    const pcjson::Value& gd = files.game_data;

    decode_bmp_8bpp(read_binary(dir / aj.at("sheet").at("file").as_string()), sheet_, palettes_[0], sheet_w_, sheet_h_);
    if (sheet_w_ != aj.at("sheet").at("width").as<int>() || sheet_h_ != aj.at("sheet").at("height").as<int>())
        bad("the sheet size differs from assets.json");

    // Palette 0 is the BMP's own. The level-clear flash is the same palette with entries 0..3 replaced
    // by the colours in assets.json (the BMP cannot carry a second palette).
    palettes_[1] = palettes_[0];
    const auto flash = flash_colours_of(aj.at("palettes").at("cga1_flash"));
    for (std::size_t i = 0; i < kFlashColours; ++i) palettes_[1][i] = flash[i];

    info_ = {};
    std::array<bool, kImageCount> found{};
    for (const auto& a : aj.at("assets").as_array()) {
        const std::string& name = a.at("name").as_string();
        for (std::size_t i = 0; i < kImageCount; ++i) {
            if (name != kNames[i]) continue;
            ImageInfo& ii = info_[i];
            ii.x = a.at("x").as<int>();
            ii.y = a.at("y").as<int>();
            ii.width = a.at("width").as<int>();
            ii.height = a.at("height").as<int>();
            ii.frame_w = a.at("frame_width").as<int>();
            ii.frame_h = a.at("frame_height").as<int>();
            ii.frames = a.at("frames").as<int>();
            const pcjson::Value& t = a.at("transparent_index");
            ii.transparent = t.is_number() ? t.as<int>() : -1;
            if (ii.x < 0 || ii.y < 0 || ii.x + ii.width > sheet_w_ || ii.y + ii.height > sheet_h_ ||
                ii.frame_w * ii.frames != ii.width)
                bad(name + " does not fit the sheet");
            found[i] = true;
        }
    }
    for (std::size_t i = 0; i < kImageCount; ++i)
        if (!found[i]) bad(std::string("image ") + kNames[i] + " is missing");

    const pcjson::Value& h = gd.at("hud");
    layout_ = {};
    layout_.background = point_of(h.at("background_xy"));
    layout_.score_label = point_of(h.at("score_label_xy"));
    layout_.score_digits = point_of(h.at("score_digits_xy"));
    layout_.score_zero = point_of(h.at("score_zero_xy"));
    layout_.high_label = point_of(h.at("high_label_xy"));
    layout_.high_digits = point_of(h.at("high_digits_xy"));
    layout_.high_zero = point_of(h.at("high_zero_xy"));
    layout_.ready = point_of(h.at("ready_xy"));
    layout_.fruit_points_popup = point_of(h.at("fruit_points_popup_xy"));
    layout_.score_digit_count = h.at("score_digit_count").as<int>();
    layout_.lives_x = h.at("lives_icons").at("x").as<int>();
    layout_.lives_first_y = h.at("lives_icons").at("first_y").as<int>();
    layout_.lives_step_y = h.at("lives_icons").at("step_y").as<int>();
    layout_.level_x = h.at("level_icons").at("x").as<int>();
    layout_.level_first_y = h.at("level_icons").at("first_y").as<int>();
    layout_.level_step_y = h.at("level_icons").at("step_y").as<int>();
    layout_.level_max = h.at("level_icons").at("max").as<int>();
    layout_.maze_origin_x = 52;  // "8*col+52", "8*row-4" (hud.maze_tile_origin)
    layout_.maze_origin_y = -4;
    const auto fy = point_of(gd.at("fruit").at("position_yx"));
    layout_.fruit_y = fy.x;
    layout_.fruit_x = fy.y;
    layout_.pellets.clear();
    for (const pcjson::Value& p : gd.at("pellets").as_array()) layout_.pellets.push_back({p.at("col").as<int>(), p.at("row").as<int>()});
}

const std::uint8_t* Assets::frame(ImageId id, int frame) const noexcept {
    const ImageInfo& ii = info(id);
    return sheet_.data() + static_cast<std::size_t>(ii.y) * static_cast<std::size_t>(sheet_w_) +
           static_cast<std::size_t>(ii.x + frame * ii.frame_w);
}

}  // namespace pcman::view
