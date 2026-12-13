# PC-Man Win

A C++, 64-bit Windows port of **PCMANV2.COM**, a 1982 DOS CGA Pac-Man by Greg Kuperberg. As far as I can tell, gameplay, ghost movement, scoring, and timing follow PCMANV2.COM 100% (except for one bug fix).
![PC-Man Win game play](screenshot1.png)
In this port, the game's random seed is settable in GUI, and the game is completely deterministic, so you can play the same game repeatedly to try to get better scores.

The port is written in C++20, uses only Windows API (no external libraries), and links the C++ runtime
statically, so needs no redistributable files.


## Playing

Run `pcmanwin.exe`. The start window shows the high-score list (top 8) and these controls:

- **New Game** starts a game in its own window.
- **Options** chooses the window size (1x to 4x, default 2x), used from the next game.
- **Info** shows a summary of the keys.
- **Starting random seed** (0 to 65535) sets the random numbers the game use.

![PC-Man Win startup window](screenshot0.png)

Keys:

| Key | Action |
| --- | --- |
| Arrow keys | Steer Pac-Man (the latest key you pressed is used at the next turn) |
| ESC, or the window's close button | Pause, and ask "Do you want to abort game?" (No is the default) |
| Ctrl-S | Sound on or off (in a game and in the start window) |

When a game ends (or you abort it), the game window closes and the start window comes back. If your
score makes the top 8, you are asked for your name.

High scores and settings are saved in `%AppData%\PCManWin\` (`highscores.json`, `settings.json`).

## Building

Requirements:

- Windows 10 or later, 64-bit.
- Visual Studio 2022 or later with the **Desktop development with C++** workload. It includes the MSVC
  compiler, CMake, Ninja and the Windows SDK (which provides XAudio2).


### With the Visual Studio IDE

1. Start Visual Studio and choose **File > Open > Folder...**, then select this folder (the one that
   contains `CMakeLists.txt`). Visual Studio configures the project by itself.
2. In the configuration drop-down on the toolbar, pick **Windows x64 Release (optimize for speed)**
   (or **Windows x64 Debug**).
3. Choose **Build > Build All**.
4. The program is `out\build\win-x64-release\pcmanwin.exe`. The build also copies the four game files
   (`assets.json`, `game_data.json`, `sounds.json`, `sprites.bmp`) into that folder. Run the EXE from
   there, or copy the whole folder anywhere: the game files must stay in the same folder as the EXE.

Use `win-x64-debug` for a debug build.

## Source layout

| Folder | Contents |
| --- | --- |
| `src_portable/` | Game engine (`core_*`), picture composer, sprite and high-score handling (`view_*`), sound synthesis, timing and the per-tick presenter (`shell_*`), and the JSON reader and writer. Plain C++20 with no Windows calls. |
| `src_win/` | The Windows part: dialogs, game window, timing loop, input, and XAudio2 sound output. |
| `resources/` | Dialog definitions, icon, banner, version information and application manifest. |
| `data/` | The game files: `sprites.bmp` (all images, one 8-bit sheet with its palette), `assets.json`, `game_data.json` (maze, level table, constants) and `sounds.json`. They are copied beside the EXE at build time. |

The game data are saved plain JSON files and an 8-bit BMP, so the game can be recolored or tweaked to some extent without rebuilding the EXE.

## Command-line options

For testing only: `--level N` (1 to 12), `--endless` (the last
life never dies), `--raw-sound` (disable waveform filtering that emulates original PC speaker) and
`--tick-report FILE` (on exit, write timing figures for the engine, sound, drawing and blit stages).

## Credits

- **PCMANV2.COM** (1982) was written by Greg Kuperberg, which was an unofficial clone of the Pac-man game by Namco. This is an unofficial port of PCMANV2.COM. The graphics and sounds in `data/` were extracted from the DOS COM file.
  they remain the work of their original authors.
- This port was made using **Claude**, an AI assistant made by
  [Anthropic](https://www.anthropic.com). Claude disassembled the original game and
  documented the game's rules, wrote almost all the code, and built
  the test suite and the 8086 emulator used to check the engine against the original. The project
  owner directed the work, made design decisions, and built and tested the port on Windows.
