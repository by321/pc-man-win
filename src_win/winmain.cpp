// winmain.cpp - the Win32 shell: main dialog, game window, message loop, ticks.   (WINDOWS ONLY)
//
// NOT compiled or run by the author (the sandbox has no Windows headers); expect to fix small
// compile errors on the first build. Everything that has a decision in it lives in the portable,
// tested files: GameSession (flow), Presenter (sound, picture), TickScheduler/TickStats (timing),
// parse_cli/parse_seed (arguments). This file only connects them to Windows.
//
// Flow (plan 6): main dialog (modeless, our own message loop) -> New Game hides it and opens the
// game window -> the game ends (game over, or abort by ESC/X + Yes) -> the game window closes and the
// main dialog shows again -> if the score qualifies, the name box opens, owned by the main dialog.
// X on the main dialog exits the program; ESC there does nothing.
//
// Per tick: run_tick, sound for that tick, picture update (GameSession::tick), then the changed
// rectangles are stretched straight to the window (no InvalidateRect). WM_PAINT stretches everything.
// The picture is the composer's 8-bit frame of palette indices. It lives in the pixels of a DIB section
// (PictureDib) that is selected into a memory DC, and the palette is that DIB's colour table, so there is
// no conversion to RGB in the program; StretchBlt copies from the memory DC to the window.

#include <windows.h>
#include <commctrl.h>
#include <mmsystem.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <cwchar>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <system_error>
#include <string>
#include <vector>

#include "core_engine.h"
#include "json_pc.h"
#include "view_assets.h"
#include "view_highscores.h"
#include "shell_options.h"
#include "shell_presenter.h"
#include "shell_session.h"
#include "shell_synth.h"
#include "shell_pcm.h"
#include "shell_ticker.h"
#include "resource.h"
#include "xaudio_sink.h"

static_assert(sizeof(wchar_t) == sizeof(char16_t), "Windows wchar_t is UTF-16");

namespace {

using namespace pcman;
using namespace pcman::win;

constexpr wchar_t kGameClass[] = L"PcmanWinGameWindow";
constexpr wchar_t kAppTitle[] = L"PC-Man Win";

// ---- text conversions ---------------------------------------------------------------------------

std::wstring to_wide(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), w.data(), n);
    return w;
}

std::string to_utf8(const wchar_t* w) {
    const int len = static_cast<int>(wcslen(w));
    if (len == 0) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, len, s.data(), n, nullptr, nullptr);
    return s;
}

std::u16string to_u16(const wchar_t* w) { return std::u16string(reinterpret_cast<const char16_t*>(w)); }

std::wstring to_wide(const std::u16string& s) {
    return std::wstring(reinterpret_cast<const wchar_t*>(s.data()), s.size());
}

std::int64_t qpc_now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

Stamp local_stamp() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    return Stamp{t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond};
}

std::int64_t qpc_frequency() {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return f.QuadPart;
}

// ---- the application ----------------------------------------------------------------------------

// Describes the picture's DIB: kScreenW x kScreenH, 8 bits per pixel, top-down, with a 256-entry
// colour table (BITMAPINFO itself has room for only one entry, so the table is declared here).
struct PictureInfo {
    BITMAPINFOHEADER header;
    RGBQUAD colours[view::kPaletteSize];
};

PictureInfo picture_info() {
    PictureInfo bi = {};
    bi.header.biSize = sizeof(bi.header);
    bi.header.biWidth = view::kScreenW;  // 320: already a multiple of 4, so rows have no padding
    bi.header.biHeight = -view::kScreenH;  // negative: top-down, row 0 at the top
    bi.header.biPlanes = 1;
    bi.header.biBitCount = 8;
    bi.header.biCompression = BI_RGB;
    bi.header.biClrUsed = view::kPaletteSize;
    bi.header.biClrImportant = view::kPaletteSize;
    return bi;
}

// The picture: a DIB section selected into a memory DC. The composer draws straight into bits(), and the
// blit is StretchBlt from dc() (milestone 19; before it the composer's own buffer went to StretchDIBits,
// which hands GDI the pixels again on every call). The colour table is changed with set_colours().
class PictureDib {
public:
    PictureDib() = default;
    PictureDib(const PictureDib&) = delete;
    PictureDib& operator=(const PictureDib&) = delete;
    ~PictureDib() { destroy(); }

    bool create() {
        const PictureInfo bi = picture_info();
        mem_ = CreateCompatibleDC(nullptr);  // compatible with the screen; no window is needed yet
        if (mem_ == nullptr) return false;
        void* bits = nullptr;
        dib_ = CreateDIBSection(mem_, reinterpret_cast<const BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
        if (dib_ == nullptr || bits == nullptr) {
            destroy();
            return false;
        }
        old_ = SelectObject(mem_, dib_);
        bits_ = static_cast<std::uint8_t*>(bits);
        return true;
    }
    HDC dc() const noexcept { return mem_; }
    std::uint8_t* bits() const noexcept { return bits_; }  // kScreenW x kScreenH indices, top-down, no padding
    void set_colours(const RGBQUAD* colours) { SetDIBColorTable(mem_, 0, view::kPaletteSize, colours); }

private:
    void destroy() {
        if (mem_ != nullptr && old_ != nullptr) SelectObject(mem_, old_);  // a bitmap must not be deleted while selected
        if (dib_ != nullptr) DeleteObject(dib_);
        if (mem_ != nullptr) DeleteDC(mem_);
        mem_ = nullptr;
        dib_ = nullptr;
        old_ = nullptr;
        bits_ = nullptr;
    }

    HDC mem_ = nullptr;
    HBITMAP dib_ = nullptr;
    HGDIOBJ old_ = nullptr;
    std::uint8_t* bits_ = nullptr;
};

enum class Mode { Menu, Playing };

static_assert(IDC_SCALE4 - IDC_SCALE1 == view::kMaxScale - view::kMinScale, "one radio button per scale");

class App {
public:
    App(HINSTANCE inst, const CliOptions& cli)
        : inst_(inst), cli_(cli), sched_(qpc_frequency()), stats_(qpc_frequency()) {
        started_ = local_stamp();
        if (!cli_.tick_report.empty()) phases_.emplace(qpc_frequency(), qpc_now);  // stage timing only for --tick-report
    }
    ~App() { end_timer_resolution(); }

    bool load_data(std::wstring& error);
    bool create_main_dialog(int show_cmd);
    int run();
    void finish();  // on exit: engine shutdown and the tick report

    // Window procedures call these.
    INT_PTR main_dialog_proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT game_proc(HWND, UINT, WPARAM, LPARAM);

private:
    void init_list_view();
    void refresh_list();
    void fit_list();
    void toggle_sound_in_menu();
    void sound_toggled();
    void show_options();
    void load_user_files();
    void save_scores(HWND owner);
    void flush_settings(HWND owner);
    void update_main_title();
    void start_game();
    bool create_game_window();
    void fit_client(UINT dpi, const POINT* pos);
    void sync_palette();
    void stretch(HDC dc, int x0, int y0, int x1, int y1);
    void blit(const view::Rect* rects, std::size_t count);
    void do_tick(std::int64_t now);
    void on_key(WPARAM key, LPARAM flags);
    void close_request();
    void ask_abort();
    void end_game();
    void game_destroyed();
    std::u16string ask_name();
    void play_start_tune();
    void begin_timer_resolution();
    void end_timer_resolution();
    HICON load_icon() const { return LoadIconW(inst_, MAKEINTRESOURCEW(IDI_PCMANWIN)); }

    HINSTANCE inst_;
    CliOptions cli_;
    HWND main_ = nullptr;
    HWND game_ = nullptr;
    HDC game_dc_ = nullptr;  // the game window's own DC (CS_OWNDC): fetched once, freed by Windows with the window
    Mode mode_ = Mode::Menu;

    view::Assets assets_;
    SoundBank sounds_;
    Engine engine_;
    PictureDib picture_;                    // before presenter_: the presenter draws into it, so it is destroyed after it
    NullAudioSink null_sink_;               // used when there is no audio device
    std::unique_ptr<XAudioSink> xaudio_;
    AudioSink* sink_ = &null_sink_;
    std::unique_ptr<Presenter> presenter_;
    std::unique_ptr<GameSession> session_;
    view::HighScores scores_;
    view::Settings settings_;
    std::filesystem::path scores_path_, settings_path_;  // %AppData%\\PCManWin\\...
    bool scores_unreadable_ = false;    // the file exists but could not be read: set aside before saving
    bool settings_unreadable_ = false;
    bool settings_dirty_ = false;

    TickScheduler sched_;
    TickStats stats_;
    std::optional<PhaseStats> phases_;  // set only with --tick-report
    Stamp started_;                     // when the program started, for the --tick-report header
    bool timer_resolution_ = false;

    // The picture is the 8-bit index frame in picture_, and Windows does the colours and the scaling:
    // StretchBlt with COLORONCOLOR copies every source pixel to scale x scale device pixels. palette_id_ is
    // the palette now in the DIB's colour table (-1 when it must be set again).
    int scale_ = view::kDefaultScale;
    int palette_id_ = -1;
};

App* g_app = nullptr;

INT_PTR CALLBACK MainDlgProc(HWND h, UINT m, WPARAM w, LPARAM l) { return g_app->main_dialog_proc(h, m, w, l); }
LRESULT CALLBACK GameWndProc(HWND h, UINT m, WPARAM w, LPARAM l) { return g_app->game_proc(h, m, w, l); }

// ---- files in %AppData% ---------------------------------------------------------------------------

std::filesystem::path exe_dir() {
    wchar_t exe[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    return std::filesystem::path(exe).parent_path();
}

std::filesystem::path user_dir() {
    wchar_t buf[MAX_PATH * 2] = {};
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, static_cast<DWORD>(std::size(buf)));
    const std::filesystem::path base = (n > 0 && n < std::size(buf)) ? std::filesystem::path(buf) : exe_dir();
    return base / L"PCManWin";
}

// A file that exists but cannot be read is renamed to NAME.bad before it is replaced.
void set_aside(const std::filesystem::path& file) {
    std::error_code ec;
    std::filesystem::path bad = file;
    bad += L".bad";
    std::filesystem::remove(bad, ec);
    std::filesystem::rename(file, bad, ec);
}

// ---- start-up -----------------------------------------------------------------------------------

bool App::load_data(std::wstring& error) {
    try {
        const GameFiles files = load_game_files(exe_dir());  // the game files are beside the EXE; each is read once
        engine_.initialize(files);
        assets_.load(files);
        sounds_.load(files);
    } catch (const std::exception& e) {
        error = L"Cannot load the game files (assets.json, game_data.json, sounds.json and sprites.bmp must be in the same folder as the program):\n\n" + to_wide(e.what());
        return false;
    }
    {   // No audio device is not an error: the game is simply silent.
        auto sink = std::make_unique<XAudioSink>();
        std::wstring ignored;
        if (sink->init(ignored)) {
            xaudio_ = std::move(sink);
            sink_ = xaudio_.get();
        }
    }
    if (!picture_.create()) {
        error = L"Cannot create the picture buffer.";
        return false;
    }
    presenter_ = std::make_unique<Presenter>(assets_, sounds_, *sink_, !cli_.raw_sound, picture_.bits());
    session_ = std::make_unique<GameSession>(engine_, *presenter_);
    if (phases_) session_->set_timing(&*phases_);
    load_user_files();
    session_->set_sound(settings_.sound);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = GameWndProc;
    wc.hInstance = inst_;
    wc.style = CS_OWNDC;  // the window keeps one DC for its whole life (game_dc_), so a blit needs no GetDC/ReleaseDC
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;  // every pixel is painted from the picture
    wc.lpszClassName = kGameClass;
    wc.hIcon = load_icon();
    wc.hIconSm = wc.hIcon;
    if (!RegisterClassExW(&wc)) {
        error = L"Cannot register the game window class.";
        return false;
    }
    return true;
}

void App::load_user_files() {
    const std::filesystem::path dir = user_dir();
    scores_path_ = dir / L"highscores.json";
    settings_path_ = dir / L"settings.json";
    std::wstring warning;
    try {
        scores_.load(scores_path_);
    } catch (const std::exception& e) {
        scores_unreadable_ = true;
        warning += L"The high score file cannot be read (" + to_wide(e.what()) +
                   L").\nThe list starts empty; the old file is kept as highscores.json.bad.\n\n";
    }
    try {
        settings_.load(settings_path_);
    } catch (const std::exception& e) {
        settings_unreadable_ = true;
        warning += L"The settings file cannot be read (" + to_wide(e.what()) +
                   L").\nThe defaults are used; the old file is kept as settings.json.bad.\n\n";
    }
    if (!warning.empty()) MessageBoxW(nullptr, warning.c_str(), kAppTitle, MB_OK | MB_ICONWARNING);
}

void App::save_scores(HWND owner) {
    try {
        if (scores_unreadable_) {
            set_aside(scores_path_);
            scores_unreadable_ = false;
        }
        scores_.save(scores_path_);
    } catch (const std::exception& e) {
        MessageBoxW(owner, (L"Cannot save the high scores:\n\n" + to_wide(e.what())).c_str(), kAppTitle,
                    MB_OK | MB_ICONWARNING);
    }
}

void App::flush_settings(HWND owner) {
    if (!settings_dirty_) return;
    settings_dirty_ = false;
    try {
        if (settings_unreadable_) {
            set_aside(settings_path_);
            settings_unreadable_ = false;
        }
        settings_.save(settings_path_);
    } catch (const std::exception& e) {
        MessageBoxW(owner, (L"Cannot save the settings:\n\n" + to_wide(e.what())).c_str(), kAppTitle,
                    MB_OK | MB_ICONWARNING);
    }
}

// Sound was switched with Ctrl-S. In a game the file is written when the game ends, so the disk
// cannot delay a tick.
void App::sound_toggled() {
    settings_.sound = session_->sound_on();
    settings_dirty_ = true;
}

bool App::create_main_dialog(int show_cmd) {
    main_ = CreateDialogParamW(inst_, MAKEINTRESOURCEW(IDD_MAIN_DIALOG), nullptr, MainDlgProc, 0);
    if (!main_) return false;
    update_main_title();  // "(sound off)" when the saved setting says so
    ShowWindow(main_, show_cmd);
    play_start_tune();
    return true;
}

// ---- main dialog --------------------------------------------------------------------------------

void App::init_list_view() {
    HWND list = GetDlgItem(main_, IDC_LISTVIEW);
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
    LVCOLUMNW col = {};
    col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    col.pszText = const_cast<LPWSTR>(L"Name");
    col.cx = 240;
    ListView_InsertColumn(list, 0, &col);
    col.pszText = const_cast<LPWSTR>(L"Score");
    col.cx = 80;
    ListView_InsertColumn(list, 1, &col);
    for (int i = 0; i < static_cast<int>(view::kMaxScores); ++i) {
        LVITEMW item = {};
        item.mask = LVIF_TEXT;
        item.iItem = i;
        item.pszText = const_cast<LPWSTR>(L"");
        ListView_InsertItem(list, &item);
    }
    refresh_list();
    fit_list();
}

// Makes the list exactly big enough for the header and 8 rows, so that no scroll bar shows: the
// control grows (pushing the controls below it and the dialog down) if it is too short, and the
// two columns fill its width.
void App::fit_list() {
    HWND list = GetDlgItem(main_, IDC_LISTVIEW);
    RECT client = {};
    GetClientRect(list, &client);
    const DWORD need = ListView_ApproximateViewRect(list, -1, -1, static_cast<int>(view::kMaxScores));
    const int diff = static_cast<int>(HIWORD(need)) + 4 - client.bottom;  // 4 pixels of slack
    if (diff > 0) {
        RECT lr = {};
        GetWindowRect(list, &lr);
        MapWindowPoints(nullptr, main_, reinterpret_cast<POINT*>(&lr), 2);
        for (HWND c = GetWindow(main_, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
            if (c == list) continue;
            RECT r = {};
            GetWindowRect(c, &r);
            MapWindowPoints(nullptr, main_, reinterpret_cast<POINT*>(&r), 2);
            if (r.top >= lr.bottom)
                SetWindowPos(c, nullptr, r.left, r.top + diff, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        SetWindowPos(list, nullptr, 0, 0, lr.right - lr.left, lr.bottom - lr.top + diff,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        RECT wr = {};
        GetWindowRect(main_, &wr);
        SetWindowPos(main_, nullptr, 0, 0, wr.right - wr.left, wr.bottom - wr.top + diff,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    GetClientRect(list, &client);
    const int score_width = MulDiv(80, static_cast<int>(GetDpiForWindow(main_)), 96);
    ListView_SetColumnWidth(list, 0, client.right - score_width);
    ListView_SetColumnWidth(list, 1, score_width);
}

// Ctrl-S on the main dialog: sound on or off.
void App::toggle_sound_in_menu() {
    session_->toggle_sound();  // also mutes or unmutes the sink
    sound_toggled();
    flush_settings(main_);
    update_main_title();
    if (!session_->sound_on()) sink_->flush();  // cuts the start tune short if it is still playing
}

void App::update_main_title() {
    if (main_) SetWindowTextW(main_, session_->sound_on() ? L"PC-Man Win" : L"PC-Man Win (sound off)");
}

void App::refresh_list() {
    HWND list = GetDlgItem(main_, IDC_LISTVIEW);
    const auto& entries = scores_.entries();
    for (int i = 0; i < static_cast<int>(view::kMaxScores); ++i) {
        std::wstring name, score;
        if (static_cast<std::size_t>(i) < entries.size()) {
            name = to_wide(entries[static_cast<std::size_t>(i)].name);
            score = std::to_wstring(entries[static_cast<std::size_t>(i)].score);
        }
        ListView_SetItemText(list, i, 0, const_cast<LPWSTR>(name.c_str()));
        ListView_SetItemText(list, i, 1, const_cast<LPWSTR>(score.c_str()));
    }
}

INT_PTR App::main_dialog_proc(HWND h, UINT m, WPARAM w, LPARAM) {
    switch (m) {
        case WM_INITDIALOG: {
            main_ = h;
            SetDlgItemTextW(h, IDC_RAND_SEED, L"0");  // every run starts with 0; not saved
            SendDlgItemMessageW(h, IDC_RAND_SEED, EM_LIMITTEXT, 5, 0);
            init_list_view();
            const HICON icon = load_icon();
            SendMessageW(h, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
            SendMessageW(h, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
            return TRUE;  // focus goes to the default control chosen by the system (New Game)
        }
        case WM_COMMAND:
            switch (LOWORD(w)) {
                case IDC_NEWGAME:
                    start_game();
                    return TRUE;
                case IDC_OPTIONS:
                    show_options();
                    return TRUE;
                case IDC_INFO:
                    MessageBoxW(h,
                                L"PC-Man Win: a port of PCMANV2.COM (1982) by Greg Kuperberg\n\n"
                                L"Arrow keys: move Pac-Man\n"
                                L"ESC: pause, and ask whether to abort the game\n"
                                L"Ctrl-S: sound on or off",
                                kAppTitle, MB_OK | MB_ICONINFORMATION);
                    return TRUE;
                case IDCANCEL:  // ESC does nothing here
                    return TRUE;
            }
            break;
        case WM_CLOSE:  // the X button: exit the program
            DestroyWindow(h);
            return TRUE;
        case WM_DESTROY:
            main_ = nullptr;
            PostQuitMessage(0);
            return TRUE;
    }
    return FALSE;
}

INT_PTR CALLBACK OptionsDlgProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_INITDIALOG: {
            SetWindowLongPtrW(h, DWLP_USER, l);
            const int scale = *reinterpret_cast<int*>(l);
            CheckRadioButton(h, IDC_SCALE1, IDC_SCALE4, IDC_SCALE1 + scale - view::kMinScale);
            return TRUE;
        }
        case WM_COMMAND:
            if (LOWORD(w) == IDOK) {
                int* scale = reinterpret_cast<int*>(GetWindowLongPtrW(h, DWLP_USER));
                for (int i = 0; i < view::kMaxScale - view::kMinScale + 1; ++i)
                    if (IsDlgButtonChecked(h, IDC_SCALE1 + i) == BST_CHECKED) *scale = view::kMinScale + i;
                EndDialog(h, IDOK);
                return TRUE;
            }
            if (LOWORD(w) == IDCANCEL) {
                EndDialog(h, IDCANCEL);
                return TRUE;
            }
            break;
    }
    return FALSE;
}

// The scale applies to the next game, not to one in progress.
void App::show_options() {
    int scale = settings_.scale;
    if (DialogBoxParamW(inst_, MAKEINTRESOURCEW(IDD_OPTIONS_DIALOG), main_, OptionsDlgProc,
                        reinterpret_cast<LPARAM>(&scale)) == IDOK &&
        scale != settings_.scale) {
        settings_.scale = scale;
        settings_dirty_ = true;
        flush_settings(main_);
    }
}

// ---- starting a game and the game window ----------------------------------------------------------

void App::start_game() {
    if (mode_ != Mode::Menu) return;
    wchar_t text[16] = {};
    GetDlgItemTextW(main_, IDC_RAND_SEED, text, static_cast<int>(std::size(text)));
    const std::optional<std::uint16_t> seed = parse_seed(to_u16(text));
    if (!seed) {
        MessageBoxW(main_, L"The starting random seed must be a number from 0 to 65535.", kAppTitle,
                    MB_OK | MB_ICONWARNING);
        SetFocus(GetDlgItem(main_, IDC_RAND_SEED));
        SendDlgItemMessageW(main_, IDC_RAND_SEED, EM_SETSEL, 0, -1);
        return;
    }
    if (!create_game_window()) {
        MessageBoxW(main_, L"Cannot create the game window.", kAppTitle, MB_OK | MB_ICONERROR);
        return;
    }
    StartOptions opt;
    opt.rng_seed = *seed;
    opt.start_level = cli_.level;
    opt.start_lives = cli_.lives;
    opt.endless_last_life = cli_.endless;
    session_->start(opt);  // draws the first frame into the presenter's picture
    palette_id_ = -1;      // the colour table is filled again before the first copy

    ShowWindow(main_, SW_HIDE);
    ShowWindow(game_, SW_SHOWNORMAL);
    UpdateWindow(game_);
    SetForegroundWindow(game_);
    SetFocus(game_);

    mode_ = Mode::Playing;
    begin_timer_resolution();
    stats_.mark_gap();
    sched_.restart(qpc_now());
}

// Window size for a client area of exactly 320 x 200 times the scale, in device pixels.
void App::fit_client(UINT dpi, const POINT* pos) {
    RECT r = {0, 0, view::kScreenW * scale_, view::kScreenH * scale_};
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(game_, GWL_STYLE));
    const DWORD ex_style = static_cast<DWORD>(GetWindowLongPtrW(game_, GWL_EXSTYLE));
    AdjustWindowRectExForDpi(&r, style, FALSE, ex_style, dpi);
    UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
    if (!pos) flags |= SWP_NOMOVE;
    SetWindowPos(game_, nullptr, pos ? pos->x : 0, pos ? pos->y : 0, r.right - r.left, r.bottom - r.top, flags);
}

bool App::create_game_window() {
    scale_ = cli_.scale_given ? cli_.scale : settings_.scale;  // --scale overrides the saved setting
    RECT at = {};
    GetWindowRect(main_, &at);  // the start window; the game window opens centred on it
    const UINT dpi = GetDpiForWindow(main_);
    constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;  // fixed size
    RECT r = {0, 0, view::kScreenW * scale_, view::kScreenH * scale_};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    const int w = r.right - r.left, h = r.bottom - r.top;
    int x = (at.left + at.right - w) / 2, y = (at.top + at.bottom - h) / 2;
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(MonitorFromWindow(main_, MONITOR_DEFAULTTONEAREST), &mi)) {  // keep it on the screen
        x = std::max(static_cast<int>(mi.rcWork.left), std::min(x, static_cast<int>(mi.rcWork.right) - w));
        y = std::max(static_cast<int>(mi.rcWork.top), std::min(y, static_cast<int>(mi.rcWork.bottom) - h));
    }
    // No owner: an owned window would be hidden together with the (hidden) main dialog.
    game_ = CreateWindowExW(0, kGameClass, kAppTitle, style, x, y, w, h, nullptr, nullptr, inst_, nullptr);
    if (game_ == nullptr) return false;
    game_dc_ = GetDC(game_);  // with CS_OWNDC this is always the same DC, and ReleaseDC would do nothing
    if (game_dc_ != nullptr) SetStretchBltMode(game_dc_, COLORONCOLOR);  // plain pixel copies, no blending (the default mode would drop or mix pixels)
    return true;
}

// Sets the DIB's colour table from the presenter's palette when the palette in force has changed (the
// level-clear flash switches it). Only the table is replaced; the picture itself needs no conversion.
void App::sync_palette() {
    if (palette_id_ == presenter_->palette_id()) return;
    const view::Palette& p = presenter_->palette();
    RGBQUAD colours[view::kPaletteSize];
    for (std::size_t i = 0; i < view::kPaletteSize; ++i) {
        colours[i].rgbRed = p[i].r;
        colours[i].rgbGreen = p[i].g;
        colours[i].rgbBlue = p[i].b;
        colours[i].rgbReserved = 0;
    }
    picture_.set_colours(colours);
    palette_id_ = presenter_->palette_id();
}

// Copies the source rectangle (x0,y0)-(x1,y1) of the picture to the window, scale_ times larger. The memory
// DC's origin is the picture's top-left corner whatever the DIB's row order, so the source is just the rectangle.
// (Milestones 11-18d passed row slices of the buffer to StretchDIBits, with a header per call.)
void App::stretch(HDC dc, int x0, int y0, int x1, int y1) {
    if (x1 <= x0 || y1 <= y0) return;
    sync_palette();
    StretchBlt(dc, x0 * scale_, y0 * scale_, (x1 - x0) * scale_, (y1 - y0) * scale_,  // destination
               picture_.dc(), x0, y0, x1 - x0, y1 - y0, SRCCOPY);                      // source
}

void App::blit(const view::Rect* rects, std::size_t count) {
    if (!game_ || !game_dc_ || IsIconic(game_)) return;  // WM_PAINT repaints everything on restore
    StageTimer timer(phases_ ? &*phases_ : nullptr, Stage::Blit);
    const HDC dc = game_dc_;
    // One StretchBlt call for the bounding box of all the changed rectangles, not one call per rectangle:
    // GDI has a fixed cost per call (with an 8-bit source it also translates the colour table every time), and
    // measurements showed that this cost outweighs copying the extra pixels in the box (milestone 15b).
    // Milestone 17b tried a separate call for the left-hand HUD digits; it measured a little slower, so it was dropped.
    if (count > 0) {
        int x0 = rects[0].x0, y0 = rects[0].y0, x1 = rects[0].x1, y1 = rects[0].y1;
        for (std::size_t i = 1; i < count; ++i) {
            x0 = std::min(x0, rects[i].x0);
            y0 = std::min(y0, rects[i].y0);
            x1 = std::max(x1, rects[i].x1);
            y1 = std::max(y1, rects[i].y1);
        }
        stretch(dc, x0, y0, x1, y1);
    }
    // The earlier version, one stretch call per rectangle (milestones 11-15):
    //
    //     for (std::size_t i = 0; i < count; ++i) stretch(dc, rects[i].x0, rects[i].y0, rects[i].x1, rects[i].y1);
    if (phases_) GdiFlush();  // GDI queues its calls; flush so the timed Blit includes the copy itself
}

LRESULT App::game_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            SetStretchBltMode(dc, COLORONCOLOR);
            stretch(dc, 0, 0, view::kScreenW, view::kScreenH);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_KEYDOWN:
            on_key(w, l);
            return 0;
        case WM_CLOSE:  // X button and Alt-F4: same as ESC
            close_request();
            return 0;
        case WM_DPICHANGED: {  // keep the client area at 320 x 200 x scale device pixels
            const RECT* suggested = reinterpret_cast<const RECT*>(l);
            const POINT pos = {suggested->left, suggested->top};
            fit_client(HIWORD(w), &pos);
            return 0;
        }
        case WM_DESTROY:
            if (h == game_) game_destroyed();
            return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

// ---- keys, abort, end of game ---------------------------------------------------------------------

void App::on_key(WPARAM key, LPARAM flags) {
    switch (key) {
        case VK_LEFT:  if (mode_ == Mode::Playing) session_->set_direction(Dir::Left); break;
        case VK_RIGHT: if (mode_ == Mode::Playing) session_->set_direction(Dir::Right); break;
        case VK_UP:    if (mode_ == Mode::Playing) session_->set_direction(Dir::Up); break;
        case VK_DOWN:  if (mode_ == Mode::Playing) session_->set_direction(Dir::Down); break;
        case VK_ESCAPE:
            close_request();
            break;
        case 'S':
            if ((GetKeyState(VK_CONTROL) & 0x8000) && !(flags & (1 << 30))) {  // not on auto-repeat
                session_->toggle_sound();
                sound_toggled();
            }
            break;
        default:
            break;
    }
}

void App::close_request() {
    if (mode_ == Mode::Playing) ask_abort();
}

// The nested message loop of MessageBox keeps our tick loop from running, so the game is paused.
void App::ask_abort() {
    session_->pause();  // drop the queued sound
    stats_.mark_gap();
    const int answer = MessageBoxW(game_, L"Do you want to abort game?", kAppTitle,
                                   MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION);
    if (mode_ != Mode::Playing) return;
    if (answer == IDYES) {
        session_->abort();
        end_game();
    } else {
        sched_.restart(qpc_now());
    }
}

// The game is over (it ended by itself, or ESC/X and Yes aborted it): close the game window, which
// brings the start dialog back, and only then, if the score qualifies, ask for the name with the start
// dialog as the owner of the name box.
void App::end_game() {
    const std::uint32_t score = session_->final_score();
    const bool qualifies = scores_.qualifies(score);
    DestroyWindow(game_);  // game_destroyed(): timer resolution back, start dialog shown again
    if (qualifies) {
        const std::u16string name = ask_name();
        if (scores_.insert(name, score) >= 0) {  // an empty name becomes "> unknown player <"
            save_scores(main_);
            refresh_list();
        }
    }
    flush_settings(main_);
}

void App::game_destroyed() {  // WM_DESTROY of the game window
    game_ = nullptr;
    game_dc_ = nullptr;  // Windows frees a CS_OWNDC window's DC when the window goes
    mode_ = Mode::Menu;
    end_timer_resolution();
    if (main_) {
        refresh_list();
        update_main_title();
        ShowWindow(main_, SW_SHOW);
        SetForegroundWindow(main_);
    }
}

INT_PTR CALLBACK NameDlgProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_INITDIALOG:
            SetWindowLongPtrW(h, DWLP_USER, l);
            SendDlgItemMessageW(h, IDC_NAME, EM_LIMITTEXT, view::kMaxNameUnits, 0);  // UTF-16 units
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(w) == IDOK) {
                wchar_t text[64] = {};
                GetDlgItemTextW(h, IDC_NAME, text, static_cast<int>(std::size(text)));
                *reinterpret_cast<std::u16string*>(GetWindowLongPtrW(h, DWLP_USER)) = to_u16(text);
                EndDialog(h, IDOK);
                return TRUE;
            }
            if (LOWORD(w) == IDCANCEL) {  // X or ESC: counts as an empty name
                EndDialog(h, IDCANCEL);
                return TRUE;
            }
            break;
    }
    return FALSE;
}

std::u16string App::ask_name() {
    std::u16string name;
    DialogBoxParamW(inst_, MAKEINTRESOURCEW(IDD_NAME_DIALOG), main_, NameDlgProc, reinterpret_cast<LPARAM>(&name));
    return name;
}

// ---- ticks and the message loop -------------------------------------------------------------------

// The start tune plays once, when the program starts (unless sound is off). A new game flushes the
// sink, which cuts it off; the main dialog does not play it again when it comes back.
void App::play_start_tune() {
    const StepList* tune = sounds_.start_tune();
    if (!tune || !session_->sound_on()) return;
    sink_->flush();
    std::vector<std::int16_t> samples = render_steps(*tune);
    if (!cli_.raw_sound) SpeakerFilter().process(samples.data(), samples.size());
    sink_->submit(samples);
}

void App::begin_timer_resolution() {
    if (!timer_resolution_ && timeBeginPeriod(1) == TIMERR_NOERROR) timer_resolution_ = true;
}

void App::end_timer_resolution() {
    if (timer_resolution_) {
        timeEndPeriod(1);
        timer_resolution_ = false;
    }
}

void App::do_tick(std::int64_t now) {
    sched_.ran(now);  // deadline grid; a stall of over one period moves the grid, ticks are never made up
    stats_.tick(now);
    {
        StageTimer whole(phases_ ? &*phases_ : nullptr, Stage::Tick);
        session_->tick();  // run_tick, then the sound, then the picture
        const auto rects = presenter_->blit_rects();
        blit(rects.data(), rects.size());
    }
    if (session_->state() == SessionState::Ended) end_game();
}

int App::run() {
    MSG msg;
    for (;;) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return static_cast<int>(msg.wParam);
            if (msg.message == WM_KEYDOWN && msg.wParam == 'S' && mode_ == Mode::Menu && main_ &&
                (msg.hwnd == main_ || IsChild(main_, msg.hwnd)) && (GetKeyState(VK_CONTROL) & 0x8000) &&
                !(msg.lParam & (1 << 30))) {  // Ctrl-S on the main dialog, not on auto-repeat
                toggle_sound_in_menu();
                continue;
            }
            if (!main_ || !IsDialogMessageW(main_, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        if (mode_ == Mode::Playing) {
            const std::int64_t now = qpc_now();
            if (sched_.due(now)) {
                do_tick(now);
            } else {
                // Plain sleep, rounded up so that we never wake early. The deadlines are a fixed
                // grid (TickScheduler::ran), so the 0..1 ms of lateness of each wake-up does not add up.
                MsgWaitForMultipleObjectsEx(0, nullptr, sched_.ms_until_due(now), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            }
        } else {
            WaitMessage();
        }
    }
}

void App::finish() {
    flush_settings(nullptr);
    engine_.shutdown();
    if (!cli_.tick_report.empty()) {
        // Each run appends one block to the file; older blocks stay.
        std::ofstream out(std::filesystem::path(to_wide(cli_.tick_report)), std::ios::binary | std::ios::app);
        out << "==== run started " << format_stamp(started_) << ", ended " << format_stamp(local_stamp()) << " ====\n";
        out << stats_.report();
        if (phases_) out << '\n' << phases_->report(1000.0 * static_cast<double>(sched_.period()) / static_cast<double>(qpc_frequency()));
        out << '\n';
    }
}

std::vector<std::string> command_line_arguments() {
    std::vector<std::string> args;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) args.push_back(to_utf8(argv[i]));
        LocalFree(argv);
    }
    return args;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show_cmd) {
    const CliResult cli = parse_cli(command_line_arguments());
    if (!cli.error.empty()) {
        MessageBoxW(nullptr, to_wide(cli.error).c_str(), kAppTitle, MB_OK | MB_ICONERROR);
        return 2;
    }
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&icc);

    App app(inst, cli.options);
    g_app = &app;
    std::wstring error;
    if (!app.load_data(error)) {
        MessageBoxW(nullptr, error.c_str(), kAppTitle, MB_OK | MB_ICONERROR);
        return 1;
    }
    if (!app.create_main_dialog(show_cmd)) {
        MessageBoxW(nullptr, L"Cannot create the main dialog.", kAppTitle, MB_OK | MB_ICONERROR);
        return 1;
    }
    const int result = app.run();
    app.finish();
    g_app = nullptr;
    return result;
}
