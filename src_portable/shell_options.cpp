#include "shell_options.h"

namespace pcman::win {

namespace {

bool parse_int(const std::string& s, int lo, int hi, int& out) {
    if (s.empty() || s.size() > 4) return false;
    int v = 0;
    for (const char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    if (v < lo || v > hi) return false;
    out = v;
    return true;
}

}  // namespace

CliResult parse_cli(const std::vector<std::string>& args) {
    CliResult r;
    for (std::size_t i = 0; i < args.size(); ++i) {
        std::string name = args[i], value;
        bool has_value = false;
        const std::size_t eq = name.find('=');
        if (name.rfind("--", 0) == 0 && eq != std::string::npos) {
            value = name.substr(eq + 1);
            name.resize(eq);
            has_value = true;
        }
        const auto need_value = [&]() -> bool {
            if (has_value) return true;
            if (i + 1 >= args.size()) return false;
            value = args[++i];
            return true;
        };
        if (name == "--endless") {
            if (has_value) { r.error = "--endless takes no value"; return r; }
            r.options.endless = true;
        } else if (name == "--raw-sound") {
            if (has_value) { r.error = "--raw-sound takes no value"; return r; }
            r.options.raw_sound = true;
        } else if (name == "--level") {
            if (!need_value() || !parse_int(value, 1, 12, r.options.level)) { r.error = "--level needs a number from 1 to 12"; return r; }
            r.options.scale_given = true;
        } else if (name == "--tick-report") {
            if (!need_value() || value.empty()) { r.error = "--tick-report needs a file name"; return r; }
            r.options.tick_report = value;
        } else {
            r.error = "unknown option: " + args[i];
            return r;
        }
    }
    return r;
}

std::optional<std::uint16_t> parse_seed(const std::u16string& text) {
    std::size_t a = 0, b = text.size();
    while (a < b && text[a] == u' ') ++a;
    while (b > a && text[b - 1] == u' ') --b;
    if (a == b || b - a > 5) return std::nullopt;
    std::uint32_t v = 0;
    for (std::size_t i = a; i < b; ++i) {
        if (text[i] < u'0' || text[i] > u'9') return std::nullopt;
        v = v * 10 + static_cast<std::uint32_t>(text[i] - u'0');
    }
    if (v > 65535) return std::nullopt;
    return static_cast<std::uint16_t>(v);
}

}  // namespace pcman::win
