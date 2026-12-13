// view_highscores.h - the high-score table and the settings, with their JSON files.
//
// Files (plan 7): highscores.json {"version":1,"entries":[{"name":"...","score":N}, ...]} and
// settings.json {"version":1,"scale":2,"sound":true}. A missing file gives the defaults. A file that
// exists but cannot be read throws pcjson::Error, so the caller can warn instead of overwriting it
// silently. Values of the wrong type or out of range fall back to the default or are skipped.
// Saving writes a temporary file and renames it over the old one (pcjson::save_file).
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "view_assets.h"

namespace pcman::view {

// ---- player names: UTF-16 <-> UTF-8 (no Windows calls) -----------------------------------------
//
// The front end gives names as std::u16string (wchar_t is 16 bits on Windows but 32 on Linux); the
// files hold UTF-8. A lone surrogate cannot be written as UTF-8 and becomes U+FFFD.

std::string to_utf8(const std::u16string& s);
std::u16string from_utf8(const std::string& s);  // invalid bytes become U+FFFD

inline constexpr std::size_t kMaxNameUnits = 20;  // UTF-16 code units (what the edit control counts)

// The name as stored: lone surrogates replaced by U+FFFD, cut to 20 code units without splitting a
// surrogate pair, and "> unknown player <" if nothing is left (plan 7).
std::u16string normalize_name(const std::u16string& name);

// ---- the high-score table and the settings -------------------------------------------------

inline constexpr std::size_t kMaxScores = 8;

struct ScoreEntry {
    std::u16string name;
    std::uint32_t score = 0;  // points (the score digits x 10)
    friend bool operator==(const ScoreEntry&, const ScoreEntry&) = default;
};

class HighScores {
public:
    const std::vector<ScoreEntry>& entries() const noexcept { return entries_; }

    // A score qualifies if it is strictly greater than the 8th entry (an empty place counts as 0).
    bool qualifies(std::uint32_t score) const noexcept;
    // Adds an entry (name normalised) below any equal scores. Returns its place 0..7, or -1 if it
    // does not qualify (the table is unchanged).
    int insert(const std::u16string& name, std::uint32_t score);

    void load(const std::filesystem::path& file);
    void save(const std::filesystem::path& file) const;

private:
    std::vector<ScoreEntry> entries_;
};

struct Settings {
    int scale = kDefaultScale;  // kMinScale..kMaxScale
    bool sound = true;
    friend bool operator==(const Settings&, const Settings&) = default;

    void load(const std::filesystem::path& file);
    void save(const std::filesystem::path& file) const;
};

}  // namespace pcman::view
