// shell_options.h - the hidden command-line options and the seed text box. No Windows calls.
//
// Hidden options (not shown anywhere in the program; for testing):
//   --level N          start level, 1..12            (default 1)
//   --lives N          starting lives, 1..255        (default 3)
//   --scale N          window scale 1..4             (default: the Options setting, 2)
//   --raw-sound        no speaker filter: the plain square wave (for comparing)
//   --endless          the last life never runs out
//   --tick-report FILE on exit, write the measured tick rate to FILE
// Both "--level N" and "--level=N" are accepted. The shell converts its arguments to UTF-8.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "view_assets.h"

namespace pcman::win {

struct CliOptions {
    int level = 1;
    int lives = 3;
    int scale = view::kDefaultScale;
    bool scale_given = false;  // --scale overrides the saved setting for this run
    bool endless = false;
    bool raw_sound = false;
    std::string tick_report;  // UTF-8 path; empty = none
};

struct CliResult {
    CliOptions options;
    std::string error;  // empty when the arguments were fine
};

// `args` are the arguments after the program name.
CliResult parse_cli(const std::vector<std::string>& args);

// The "Starting random seed" box: optional spaces, then 1 to 5 digits, value 0..65535.
// Anything else (empty, a sign, letters, too large) gives no value.
std::optional<std::uint16_t> parse_seed(const std::u16string& text);

}  // namespace pcman::win
