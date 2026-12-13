# PC-Man port (PCMANV2.COM) - top-level build.
#
# Visual Studio:  open the folder (CMake project), pick "Windows x64 Release", Build All; or
#                 cmake --preset win-x64-release && cmake --build --preset win-x64-release
#                 (or, without presets: cmake -S . -B build -G "Visual Studio 17 2022" -A x64
#                  and cmake --build build --config Release)
# The program is pcmanwin.exe; the build copies the files of data/ beside it.
cmake_minimum_required(VERSION 3.20)
project(pcman LANGUAGES CXX)

# PC-Man Win is a 64-bit program.
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "PC-Man Win is 64-bit only. With Visual Studio use:  cmake -G \"Visual Studio 17 2022\" -A x64")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  # Static CRT (/MT, /MTd): no redistributable needed.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  add_compile_options(/W4 /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor)
  # Release: optimize for speed (/O2), inline where it pays (/Ob2), no assertions. Debug: /Od /Zi.
  set(CMAKE_CXX_FLAGS_RELEASE "/O2 /Ob2 /DNDEBUG")
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

if(WIN32)
  # Unicode build; keep <windows.h> from defining min/max macros.
  add_compile_definitions(UNICODE _UNICODE NOMINMAX)
endif()

# ---- pcman_json: public header-only JSON reader/writer ----------------------
add_library(pcman_json INTERFACE)
target_include_directories(pcman_json INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src_portable)
target_compile_features(pcman_json INTERFACE cxx_std_20)

# ---- pcman_core: the engine (portable, no Windows headers) ------------------
add_library(pcman_core STATIC src_portable/core_engine.cpp)
target_include_directories(pcman_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src_portable)
target_link_libraries(pcman_core PUBLIC pcman_json)

# ---- pcman_view: portable front-end parts (assets, frame composer, scores, settings) ----
add_library(pcman_view STATIC
  src_portable/view_assets.cpp
  src_portable/view_composer.cpp
  src_portable/view_highscores.cpp)
target_include_directories(pcman_view PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src_portable)
target_link_libraries(pcman_view PUBLIC pcman_core pcman_json)

# ---- pcman_shell: the shell files that have no Windows calls (src_portable/shell_*): PCM, sound, ticker, ... ----
# Plain C++ with no Windows headers. The Win32 program links this library.
add_library(pcman_shell STATIC
  src_portable/shell_pcm.cpp
  src_portable/shell_synth.cpp
  src_portable/shell_ticker.cpp
  src_portable/shell_options.cpp
  src_portable/shell_presenter.cpp
  src_portable/shell_session.cpp)
target_include_directories(pcman_shell PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src_portable)
target_link_libraries(pcman_shell PUBLIC pcman_view pcman_core pcman_json)

# ---- data files --------------------------------------------------------------
# The game files (data/*: assets.json, game_data.json, sounds.json, sprites.bmp) are kept in the
# source tree's data/ folder, but the program looks for them in the SAME folder as the EXE: there is
# no data folder next to the program. pcman_copy_data(<target>) copies them beside the built EXE.
file(GLOB PCMAN_GAME_FILES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/data/*)
function(pcman_copy_data target)
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${PCMAN_GAME_FILES} $<TARGET_FILE_DIR:${target}>
    VERBATIM)
endfunction()

# ---- the Windows program: dialogs, game window, ticks, input, XAudio2 sound ---------------------------
# add_executable(... WIN32 ...) means "GUI subsystem" (no console window), not 32-bit.
if(WIN32)
  add_executable(pcman WIN32
    src_win/winmain.cpp
    src_win/xaudio_sink.cpp
    src_win/xaudio_sink.h
    resources/pcman.rc
    resources/pcman.manifest)          # PerMonitorV2 DPI awareness, common controls v6
  set_target_properties(pcman PROPERTIES OUTPUT_NAME pcmanwin)   # the program is pcmanwin.exe
  target_include_directories(pcman PRIVATE resources src_win)
  target_link_libraries(pcman PRIVATE pcman_shell comctl32 winmm shell32 user32 gdi32 ole32 xaudio2)
  pcman_copy_data(pcman)
endif()
