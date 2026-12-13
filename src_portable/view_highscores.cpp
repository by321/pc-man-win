#include "view_highscores.h"

#include <algorithm>

#include "json_pc.h"

namespace pcman::view {

// ---- text ----------------------------------------------------------------------------------

namespace {

constexpr char16_t kReplacement = 0xFFFD;
constexpr char16_t kUnknownPlayer[] = u"> unknown player <";

bool is_high(char16_t c) noexcept { return c >= 0xD800 && c <= 0xDBFF; }
bool is_low(char16_t c) noexcept { return c >= 0xDC00 && c <= 0xDFFF; }

}  // namespace

std::string to_utf8(const std::u16string& s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        char32_t cp = s[i];
        if (is_high(s[i]) && i + 1 < s.size() && is_low(s[i + 1])) {
            cp = 0x10000 + ((static_cast<char32_t>(s[i]) - 0xD800) << 10) + (static_cast<char32_t>(s[i + 1]) - 0xDC00);
            ++i;
        } else if (is_high(s[i]) || is_low(s[i])) {
            cp = kReplacement;
        }
        pcjson::detail::append_utf8(out, cp);
    }
    return out;
}

std::u16string from_utf8(const std::string& s) {
    std::u16string out;
    const auto* p = reinterpret_cast<const unsigned char*>(s.data());
    const auto* end = p + s.size();
    while (p < end) {
        char32_t cp = 0;
        const int n = pcjson::detail::utf8_decode(p, end, cp);
        if (n <= 0) {
            out.push_back(kReplacement);
            ++p;
            continue;
        }
        p += n;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
        } else {
            out.push_back(static_cast<char16_t>(cp));
        }
    }
    return out;
}

std::u16string normalize_name(const std::u16string& name) {
    std::u16string out;
    for (std::size_t i = 0; i < name.size(); ++i) {
        if (is_high(name[i]) && i + 1 < name.size() && is_low(name[i + 1])) {
            if (out.size() + 2 > kMaxNameUnits) break;  // never split a pair
            out.push_back(name[i]);
            out.push_back(name[i + 1]);
            ++i;
        } else {
            if (out.size() + 1 > kMaxNameUnits) break;
            out.push_back(is_high(name[i]) || is_low(name[i]) ? kReplacement : name[i]);
        }
    }
    return out.empty() ? std::u16string(kUnknownPlayer) : out;
}

// ---- high scores -----------------------------------------------------------------------------

bool HighScores::qualifies(std::uint32_t score) const noexcept {
    const std::uint32_t eighth = entries_.size() >= kMaxScores ? entries_[kMaxScores - 1].score : 0;
    return score > eighth;
}

int HighScores::insert(const std::u16string& name, std::uint32_t score) {
    if (!qualifies(score)) return -1;
    // Below every entry with an equal or higher score.
    auto at = std::find_if(entries_.begin(), entries_.end(), [&](const ScoreEntry& e) { return e.score < score; });
    const int place = static_cast<int>(at - entries_.begin());
    entries_.insert(at, ScoreEntry{normalize_name(name), score});
    if (entries_.size() > kMaxScores) entries_.resize(kMaxScores);
    return place;
}

void HighScores::load(const std::filesystem::path& file) {
    entries_.clear();
    if (!std::filesystem::exists(file)) return;
    const pcjson::Value doc = pcjson::parse_file(file);
    const pcjson::Value* list = doc.is_object() ? doc.find("entries") : nullptr;
    if (list == nullptr || !list->is_array()) return;
    for (const auto& e : list->as_array()) {
        if (!e.is_object()) continue;
        const pcjson::Value* n = e.find("name");
        const pcjson::Value* s = e.find("score");
        if (n == nullptr || s == nullptr || !n->is_string() || !s->is_int()) continue;
        const std::int64_t v = s->as_int();
        if (v < 0 || v > 0xFFFFFFFFLL) continue;
        entries_.push_back({normalize_name(from_utf8(n->as_string())), static_cast<std::uint32_t>(v)});
    }
    std::stable_sort(entries_.begin(), entries_.end(),
                     [](const ScoreEntry& a, const ScoreEntry& b) { return a.score > b.score; });
    if (entries_.size() > kMaxScores) entries_.resize(kMaxScores);
}

void HighScores::save(const std::filesystem::path& file) const {
    pcjson::Value list = pcjson::Value::array();
    for (const ScoreEntry& e : entries_) {
        pcjson::Value item = pcjson::Value::object();
        item["name"] = pcjson::Value(to_utf8(e.name));
        item["score"] = pcjson::Value(static_cast<std::int64_t>(e.score));
        list.push_back(std::move(item));
    }
    pcjson::Value doc = pcjson::Value::object();
    doc["version"] = pcjson::Value(1);
    doc["entries"] = std::move(list);
    pcjson::save_file(file, doc);
}

// ---- settings --------------------------------------------------------------------------------

void Settings::load(const std::filesystem::path& file) {
    *this = Settings{};
    if (!std::filesystem::exists(file)) return;
    const pcjson::Value doc = pcjson::parse_file(file);
    if (!doc.is_object()) return;
    if (const pcjson::Value* s = doc.find("scale"); s != nullptr && s->is_int() && s->as_int() >= kMinScale && s->as_int() <= kMaxScale)
        scale = static_cast<int>(s->as_int());
    if (const pcjson::Value* s = doc.find("sound"); s != nullptr && s->is_bool()) sound = s->as_bool();
}

void Settings::save(const std::filesystem::path& file) const {
    pcjson::Value doc = pcjson::Value::object();
    doc["version"] = pcjson::Value(1);
    doc["scale"] = pcjson::Value(scale);
    doc["sound"] = pcjson::Value(sound);
    pcjson::save_file(file, doc);
}

}  // namespace pcman::view
