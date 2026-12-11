// Breakdown Recompilation -- the Windows launcher.
//
// One window, start to finish, like the PS1 launchers:
//
//   1. First run only: ask for the player's own Breakdown ISO. Remembered.
//   2. First build only: ask where the recompiled game goes (about 3 GB; the
//      default is under %LOCALAPPDATA%). Remembered; Options can move it.
//   3. Build: tools\project\tools\build_from_iso.py turns the disc into
//      breakdown_game.dll (the recompiled game plus the xboxrecomp runtime),
//      using the Python and zig shipped in tools\. Once.
//   4. Splash: the honeycomb, Play, Exit. A finished build plays without the
//      disc image; the image is needed only to build.
//   5. Play: the menu lets go of the window and the game DLL draws into it.
//
// The game DLL claims the Xbox address space (breakdown_game_prepare) BEFORE
// this program creates its own Direct3D device for the menu: a graphics
// driver reserves address space as it starts, and the memory layout wants the
// low 4 GB windows the Xbox used. So a launch that finds a finished build
// prepares the game first, and the one launch that builds it restarts itself
// when the build is done (the only time the window closes and reopens).
//
// Where things live:
//   <folder with Breakdown.exe>\tools\   python\, zig\, toolkit\, project\, VERSION
//   %LOCALAPPDATA%\BreakdownRecomp\      settings.ini, logs\, and work\ unless
//                                        the player chose another folder for it
//                                        (settings.ini work=, see WorkDir)
//   (BREAKDOWN_TOOLS and BREAKDOWN_DATA override them, for testing)
//
// Nothing here is derived from the game; the player's disc is the only input.

#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <d3d11.h>
#include <dxgi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "imgui.h"
#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static const char *kVersion = "0.3.2";
static const int kGameApi = 1;   // must match BREAKDOWN_GAME_API in src/main.c

// ── Small helpers ───────────────────────────────────────────────

static std::string Utf8(const std::wstring &w)
{
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

static std::wstring Wide(const std::string &s)
{
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

static std::wstring Env(const wchar_t *name)
{
    wchar_t buf[4096];
    DWORD n = GetEnvironmentVariableW(name, buf, 4096);
    return (n > 0 && n < 4096) ? std::wstring(buf, n) : std::wstring();
}

static bool FileExists(const std::wstring &p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static std::wstring Join(const std::wstring &a, const std::wstring &b)
{
    if (a.empty()) return b;
    wchar_t last = a.back();
    return (last == L'\\' || last == L'/') ? a + b : a + L"\\" + b;
}

static std::wstring Trim(const std::wstring &s)
{
    size_t b = s.find_first_not_of(L" \t\r\n\""), e = s.find_last_not_of(L" \t\r\n\"");
    return b == std::wstring::npos ? std::wstring() : s.substr(b, e - b + 1);
}

static std::wstring FullPath(const std::wstring &p)
{
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetFullPathNameW(p.c_str(), MAX_PATH * 4, buf, nullptr);
    return (n > 0 && n < MAX_PATH * 4) ? std::wstring(buf, n) : p;
}

static std::wstring ReadSmallFile(const std::wstring &p)
{
    FILE *f = _wfopen(p.c_str(), L"rb");
    if (!f) return {};
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
    fclose(f);
    return Wide(s);
}

// key=value lines, UTF-8. Used for settings.ini and the build's ready.txt.
static std::map<std::wstring, std::wstring> ReadKeyValues(const std::wstring &p)
{
    std::map<std::wstring, std::wstring> kv;
    std::wstring text = ReadSmallFile(p);
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find(L'\n', pos);
        std::wstring line = text.substr(pos, nl == std::wstring::npos ? std::wstring::npos : nl - pos);
        pos = nl == std::wstring::npos ? text.size() : nl + 1;
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        size_t eq = line.find(L'=');
        if (eq != std::wstring::npos) kv[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return kv;
}

// ── Paths and settings ──────────────────────────────────────────

struct Paths {
    std::wstring app, tools, data, work, logs, settings, ready, dll, python, script;
};
static Paths g_paths;
static std::wstring g_isoPath;
static FILE *g_log;

static void Log(const char *fmt, ...)
{
    if (!g_log) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(g_log, "%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

// ── Folders ─────────────────────────────────────────────────────

static bool DirExists(const std::wstring &p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

// A full path without a trailing separator (a drive root keeps its own).
static std::wstring NormalDir(const std::wstring &p)
{
    std::wstring f = FullPath(p);
    while (f.size() > 3 && (f.back() == L'\\' || f.back() == L'/')) f.pop_back();
    return f;
}

static bool SamePath(const std::wstring &a, const std::wstring &b)
{
    std::wstring x = NormalDir(a), y = NormalDir(b);
    return CompareStringOrdinal(x.c_str(), (int)x.size(), y.c_str(), (int)y.size(), TRUE) == CSTR_EQUAL;
}

// True when `inner` is `outer` or somewhere below it.
static bool PathInside(const std::wstring &inner, const std::wstring &outer)
{
    std::wstring i = NormalDir(inner), o = NormalDir(outer);
    if (SamePath(i, o)) return true;
    if (o.back() != L'\\') o += L'\\';
    return i.size() > o.size() &&
           CompareStringOrdinal(i.c_str(), (int)o.size(), o.c_str(), (int)o.size(), TRUE) == CSTR_EQUAL;
}

// Free bytes on the drive that holds `p`, which need not exist yet: the
// nearest folder above it that does is asked. 0 when there is none (a drive
// that is not connected).
static unsigned long long FreeBytes(const std::wstring &p)
{
    std::wstring d = NormalDir(p);
    while (!DirExists(d)) {
        size_t s = d.find_last_of(L"\\/");
        if (s == std::wstring::npos) return 0;
        if (s <= 2) {   // up to the drive root, "X:\", which keeps its separator
            d = d.substr(0, 3);
            if (!DirExists(d)) return 0;
            break;
        }
        d = d.substr(0, s);
    }
    ULARGE_INTEGER avail;
    return GetDiskFreeSpaceExW(d.c_str(), &avail, nullptr, nullptr) ? avail.QuadPart : 0;
}

static std::string Gigabytes(unsigned long long bytes)
{
    char b[32];
    snprintf(b, sizeof b, "%.1f GB", bytes / 1e9);
    return b;
}

// Creates the folder (and any missing ones above it) and writes a test file
// in it, the way the PS1 launchers check a chosen folder. "" when it can be
// used, else a sentence for the player.
static std::string PrepareFolder(const std::wstring &dir)
{
    int r = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    if (r != ERROR_SUCCESS && r != ERROR_ALREADY_EXISTS && r != ERROR_FILE_EXISTS)
        return "That folder cannot be created (error " + std::to_string(r) + ").";
    if (!DirExists(dir)) return "That is a file, not a folder.";
    HANDLE h = CreateFileW(Join(dir, L".breakdown-write-test").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return "Breakdown cannot write to that folder.";
    DWORD n;
    BOOL ok = WriteFile(h, "x", 1, &n, nullptr);
    CloseHandle(h);
    return ok ? std::string() : "Breakdown cannot write to that folder.";
}

// The folder dialog (Windows' own "Browse For Folder"). It runs on a thread of
// its own, set up as a single-threaded COM apartment, because it does not work
// on the window's thread: the game DLL, prepared before the menu appears, has
// made that thread a multithreaded apartment (XAudio2 asks for one), where
// SHBrowseForFolder with the new dialog style fails -- on Windows the launcher
// froze the moment Choose folder... was pressed (0.3.1's saves button too;
// Wine does not mind). The menu keeps drawing and handling messages while the
// dialog is open, which the dialog needs, as it talks to its owner window, and
// is disabled meanwhile (see PickingFolder). One dialog at a time; the screen
// that opened it collects the answer with TakePickedFolder.
enum class PickFor { None, Saves, Work, Location };
static std::mutex g_pickLock;
static PickFor g_pickFor = PickFor::None;   // what the open dialog is for
static bool g_pickDone;
static std::wstring g_pickResult;

static bool PickingFolder()
{
    std::lock_guard<std::mutex> g(g_pickLock);
    return g_pickFor != PickFor::None && !g_pickDone;
}

static int CALLBACK PickCallback(HWND hwnd, UINT msg, LPARAM, LPARAM)
{
    // Opened from another thread, the dialog could come up behind the launcher.
    if (msg == BFFM_INITIALIZED) SetForegroundWindow(hwnd);
    return 0;
}

static void PickFolder(HWND owner, const wchar_t *title, PickFor purpose)
{
    {
        std::lock_guard<std::mutex> g(g_pickLock);
        if (g_pickFor != PickFor::None) return;
        g_pickFor = purpose;
        g_pickDone = false;
        g_pickResult.clear();
    }
    // Testing aid: BREAKDOWN_TEST_FOLDER answers the dialog, which a scripted
    // run cannot drive.
    std::wstring test = Env(L"BREAKDOWN_TEST_FOLDER");
    if (!test.empty()) {
        std::lock_guard<std::mutex> g(g_pickLock);
        g_pickResult = FullPath(test);
        g_pickDone = true;
        return;
    }
    std::wstring text = title;
    std::thread([owner, text] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        BROWSEINFOW bi = {};
        bi.hwndOwner = owner;
        bi.lpszTitle = text.c_str();
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        bi.lpfn = PickCallback;
        std::wstring out;
        if (PIDLIST_ABSOLUTE id = SHBrowseForFolderW(&bi)) {
            wchar_t path[MAX_PATH * 4];
            if (SHGetPathFromIDListW(id, path)) out = FullPath(path);
            CoTaskMemFree(id);
        }
        CoUninitialize();
        std::lock_guard<std::mutex> g(g_pickLock);
        g_pickResult = out;
        g_pickDone = true;
    }).detach();
}

// True once, when the dialog opened for `purpose` has closed; `out` is the
// folder chosen, empty if it was cancelled.
static bool TakePickedFolder(PickFor purpose, std::wstring &out)
{
    std::lock_guard<std::mutex> g(g_pickLock);
    if (g_pickFor != purpose || !g_pickDone) return false;
    out = g_pickResult;
    g_pickFor = PickFor::None;
    g_pickDone = false;
    return true;
}

static void InitPaths()
{
    wchar_t exe[MAX_PATH * 4];
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 4);
    std::wstring app = exe;
    app = app.substr(0, app.find_last_of(L"\\/"));
    g_paths.app = app;

    std::wstring tools = Env(L"BREAKDOWN_TOOLS");
    g_paths.tools = tools.empty() ? Join(app, L"tools") : FullPath(tools);

    std::wstring data = Env(L"BREAKDOWN_DATA");
    if (data.empty()) data = Join(Env(L"LOCALAPPDATA"), L"BreakdownRecomp");
    g_paths.data = FullPath(data);
    g_paths.logs = Join(g_paths.data, L"logs");
    g_paths.settings = Join(g_paths.data, L"settings.ini");
    g_paths.python = Join(g_paths.tools, L"python\\python.exe");
    g_paths.script = Join(g_paths.tools, L"project\\tools\\build_from_iso.py");

    CreateDirectoryW(g_paths.data.c_str(), nullptr);
    CreateDirectoryW(g_paths.logs.c_str(), nullptr);
}

// Options. Brightness is a slider from -50 to +50 whose middle, "Original",
// matches the original game on a PC screen; RuntimeBrightness turns it into
// the runtime's XBOXRECOMP_BRIGHTNESS. An empty save folder is the runtime's
// default, %LOCALAPPDATA%\xboxrecomp, where every earlier build kept saves.
static int g_brightness;
static std::wstring g_saveDir;
static bool g_fullscreen;
static HWND g_frame, g_view;          // the windows, further down
static void SetFullscreen(bool on);

static std::wstring DefaultSaveDir() { return Join(Env(L"LOCALAPPDATA"), L"xboxrecomp"); }
static std::wstring SaveDir() { return g_saveDir.empty() ? DefaultSaveDir() : g_saveDir; }

// Where the recompiled game goes: the extracted disc, the recompiler's
// working files and the built DLL, about 2.7 GB. settings.ini work= holds a
// folder the player chose; empty is the default, <data>\work, as in every
// earlier release. A missing work= line means the player has not been asked
// yet (an upgrade from 0.3.1 or older): the next build asks first.
// copy_from= is set only between choosing a new folder in Options and the
// restart that copies the build there (see CopyJob).
static std::wstring g_workDir, g_copyFrom;
static bool g_workAsked;

static std::wstring DefaultWorkDir() { return Join(g_paths.data, L"work"); }
static std::wstring WorkDir() { return g_workDir.empty() ? DefaultWorkDir() : g_workDir; }

static void ApplyWorkPaths()
{
    g_paths.work = WorkDir();
    g_paths.ready = Join(g_paths.work, L"ready.txt");
    g_paths.dll = Join(g_paths.work, L"build\\breakdown_game.dll");
}

// What settings.ini stores for a folder: "" for the default, so it keeps
// following the data folder.
static std::wstring StoredWorkDir(const std::wstring &dir)
{
    return SamePath(dir, DefaultWorkDir()) ? std::wstring() : NormalDir(dir);
}

static void LoadSettings()
{
    auto kv = ReadKeyValues(g_paths.settings);
    g_isoPath = kv[L"iso"];
    // "picture", not 0.2.x's "brightness": that one counted from a different
    // middle, so an old value would now mean something else.
    g_brightness = _wtoi(kv[L"picture"].c_str());
    if (g_brightness < -50) g_brightness = -50;
    if (g_brightness > 50) g_brightness = 50;
    g_saveDir = kv[L"saves"];
    g_fullscreen = kv[L"fullscreen"] == L"1";
    g_workAsked = kv.count(L"work") != 0;
    g_workDir = kv[L"work"];
    g_copyFrom = kv[L"copy_from"];
    ApplyWorkPaths();
}

static void SaveSettings()
{
    FILE *f = _wfopen(g_paths.settings.c_str(), L"wb");
    if (!f) { Log("cannot write settings.ini"); return; }
    fprintf(f, "iso=%s\n", Utf8(g_isoPath).c_str());
    fprintf(f, "picture=%d\n", g_brightness);
    fprintf(f, "saves=%s\n", Utf8(g_saveDir).c_str());
    fprintf(f, "fullscreen=%d\n", g_fullscreen ? 1 : 0);
    if (g_workAsked) fprintf(f, "work=%s\n", Utf8(g_workDir).c_str());
    if (!g_copyFrom.empty()) fprintf(f, "copy_from=%s\n", Utf8(g_copyFrom).c_str());
    fclose(f);
}

// Game and build logs pile up (106 MB on one test machine after a month).
// Keep the newest of each; launcher.log is small and kept whole.
static void PruneLogs(size_t keep = 10)
{
    for (const wchar_t *pattern : { L"game-*.log", L"build-*.log" }) {
        std::vector<std::wstring> names;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(Join(g_paths.logs, pattern).c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.push_back(fd.cFileName);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        if (names.size() <= keep) continue;
        std::sort(names.begin(), names.end());   // the names carry the date and time
        for (size_t i = 0; i + keep < names.size(); i++) DeleteFileW(Join(g_paths.logs, names[i]).c_str());
    }
}

// Handed to the game through the CRT environment it shares with this
// program (see PrepareGame); read when it starts running, so Options changed
// after the game was prepared still apply.
// The runtime applies out = in^(1/(1 + b/100)) after the game's own gamma
// ramp. The Xbox's ramp alone (b = 0) looks too bright next to the original
// game on a PC screen; the operator matched it side by side at b = -43, so
// that is the slider's middle. Each 50 steps either way halves or doubles
// that exponent: +50 is b = +14, -50 is b = -72.
static int RuntimeBrightness(int slider)
{
    const double middle = 1.0 / (1.0 - 0.43);
    double exponent = middle * pow(2.0, -slider / 50.0);
    return (int)lround(100.0 * (1.0 / exponent - 1.0));
}

static void ApplyOptions()
{
    char b[16];
    snprintf(b, sizeof b, "%d", RuntimeBrightness(g_brightness));
    _putenv_s("XBOXRECOMP_BRIGHTNESS", b);
    _wputenv_s(L"XBOXRECOMP_SAVE_DIR", g_saveDir.c_str());   // empty clears it
    Log("options: brightness %d (runtime %d), saves %s", g_brightness, RuntimeBrightness(g_brightness),
        Utf8(SaveDir()).c_str());
}

// ── Mods ────────────────────────────────────────────────────────

// The game's own Mods page (Options, then Mods, on the title screen or in the
// pause menu) keeps its settings in mods.ini in the saved games folder, one
// KEY=value line each, and the runtime reads that file once, as the game
// starts. The launcher's Mods page shows every row of it but Brightness,
// which is under Options here, and edits the same lines, leaving the rest of
// the file alone, so the two pages always agree. A missing line means the
// default, which is the runtime's own (its environment switches unset).
// Ranges and steps are the game page's (d3d8_mods.c in the engine).
enum {
    ModResolution, ModWidescreen, ModFov, ModShadows, ModMipmaps, ModAniso,
    ModBloom, ModFogIntensity, ModFogDistance, ModFogBrightness,
    ModFastPickups, ModButtonLayout, ModGodMode, ModMouseKeyboard, ModMouseSensitivity, ModInvertMouse,
    ModFrameRate,
    ModCount
};
struct ModSetting {
    const char *key;
    int def, min, max, value;
};
static ModSetting g_mods[ModCount] = {
    { "RESOLUTION", 1, 1, 4 },          { "WIDESCREEN", 0, 0, 1 },        { "FOV", 65, 65, 100 },
    { "SHADOW_QUALITY", 0, 0, 2 },      { "MIPMAPS", 0, 0, 1 },           { "ANISO", 1, 1, 16 },
    { "BLOOM_STRENGTH", 100, 0, 200 },  { "FOG_INTENSITY", 100, 0, 100 }, { "FOG_DISTANCE", 100, 50, 300 },
    { "FOG_BRIGHTNESS", 0, 0, 100 },
    { "FAST_PICKUPS", 100, 100, 400 },  { "BUTTON_LAYOUT", 0, 0, 6 },     { "GOD_MODE", 0, 0, 1 },
    { "MOUSE_KEYBOARD", 1, 0, 1 },      { "MOUSE_SENSITIVITY", 10, 1, 20 }, { "INVERT_MOUSE", 0, 0, 1 },
    { "FRAME_RATE", 30, 30, 60 },
};

static std::wstring ModsPath() { return Join(SaveDir(), L"mods.ini"); }

// As the runtime clamps: into range, and the filter down to a power of two.
static int ClampMod(int i, int v)
{
    const ModSetting &m = g_mods[i];
    v = v < m.min ? m.min : v > m.max ? m.max : v;
    if (i == ModAniso) {
        int p = 1;
        while (p * 2 <= v) p *= 2;
        v = p;
    }
    if (i == ModFrameRate) v = v >= 45 ? 60 : 30;   // one or the other, as the game's slider steps
    return v;
}

// RuntimeBrightness backwards: the slider position for a runtime value.
static int SliderBrightness(int runtime)
{
    runtime = runtime < -90 ? -90 : runtime > 100 ? 100 : runtime;   // the runtime's range
    double exponent = 1.0 / (1.0 + runtime / 100.0);
    double slider = -50.0 * log2(exponent * (1.0 - 0.43));
    return (int)lround(fmin(50.0, fmax(-50.0, slider)));
}

static void LoadMods()
{
    auto kv = ReadKeyValues(ModsPath());
    for (int i = 0; i < ModCount; i++) {
        auto it = kv.find(Wide(g_mods[i].key));
        bool set = it != kv.end() && !it->second.empty();
        g_mods[i].value = ClampMod(i, set ? _wtoi(it->second.c_str()) : g_mods[i].def);
    }
    // Brightness is in Options here and on the game's Mods page there, and
    // it is one setting: whichever page changed it last wins. The game's page
    // writes its value into mods.ini, where it outranks XBOXRECOMP_BRIGHTNESS.
    auto b = kv.find(L"BRIGHTNESS");
    if (b != kv.end() && !b->second.empty()) {
        int runtime = _wtoi(b->second.c_str());
        if (RuntimeBrightness(g_brightness) != runtime) g_brightness = SliderBrightness(runtime);
    }
}

// Sets KEY=value lines in mods.ini where they are, adds the missing ones at
// the end, and keeps every other line as it was.
static void WriteMods(const std::vector<std::pair<const char *, int>> &values)
{
    std::wstring path = ModsPath();
    std::string text = Utf8(ReadSmallFile(path)), out;
    std::vector<bool> done(values.size());
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = nl == std::string::npos ? text.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        for (size_t i = 0; i < values.size(); i++) {
            std::string key = std::string(values[i].first) + "=";
            if (line.compare(0, key.size(), key) == 0) {
                line = key + std::to_string(values[i].second);
                done[i] = true;
            }
        }
        out += line + "\r\n";
    }
    for (size_t i = 0; i < values.size(); i++)
        if (!done[i]) out += std::string(values[i].first) + "=" + std::to_string(values[i].second) + "\r\n";
    CreateDirectoryW(SaveDir().c_str(), nullptr);   // the default exists only after a first game
    FILE *f = _wfopen(path.c_str(), L"wb");
    if (!f) { Log("cannot write %s", Utf8(path).c_str()); return; }
    fwrite(out.data(), 1, out.size(), f);
    fclose(f);
}

static void SetMod(int i, int v)
{
    g_mods[i].value = ClampMod(i, v);
    WriteMods({ { g_mods[i].key, g_mods[i].value } });
}

static std::wstring BundleVersion()
{
    return Trim(ReadSmallFile(Join(g_paths.tools, L"VERSION")));
}

// ── The disc image ──────────────────────────────────────────────

// The Xbox filesystem's volume descriptor sits at sector 32 of the game
// partition, which starts at one of these offsets (trimmed image, or a full
// XGD1/2/3 dump). Same check as tools/xiso_extract.py.
static std::string ValidateIso(const std::wstring &path)
{
    if (path.empty()) return "Choose a file.";
    if (!FileExists(path)) return "That file does not exist.";
    FILE *f = _wfopen(path.c_str(), L"rb");
    if (!f) return "That file cannot be read.";
    static const long long offsets[] = { 0, 0x18300000LL, 0x0FD90000LL, 0x02080000LL };
    static const char magic[] = "MICROSOFT*XBOX*MEDIA";
    bool ok = false;
    for (long long off : offsets) {
        char buf[sizeof magic - 1];
        if (_fseeki64(f, off + 32 * 2048, SEEK_SET) == 0 &&
            fread(buf, 1, sizeof buf, f) == sizeof buf &&
            memcmp(buf, magic, sizeof buf) == 0) { ok = true; break; }
    }
    fclose(f);
    return ok ? std::string() : "That is not an Xbox disc image.";
}

// A finished build for this release of the launcher in `work`. The disc image
// it came from need not still be there: the build holds its own extracted
// copy, so the image is needed only to build (GitHub issue #1). A different
// image is only ever chosen on the disc screen, which builds again.
static bool BuildReadyIn(const std::wstring &work)
{
    auto kv = ReadKeyValues(Join(work, L"ready.txt"));
    return kv[L"version"] == BundleVersion() && FileExists(Join(work, L"build\\breakdown_game.dll"));
}

static bool BuildIsReady() { return BuildReadyIn(g_paths.work); }

// ── The game DLL ────────────────────────────────────────────────

typedef int (*GameApiFn)(void);
typedef int (*GamePrepareFn)(const wchar_t *, const wchar_t *);
typedef void (*GameRunFn)(HWND);

static GameRunFn g_gameRun;
static std::string g_gameError;
static std::wstring g_gameLog;

static bool PrepareGame()
{
    // The GPU front end every tested build has used. Set through the CRT,
    // which the game DLL shares (both link the UCRT), so its getenv sees it.
    if (Env(L"XBOXRECOMP_PFIFO_ASYNC").empty()) _putenv_s("XBOXRECOMP_PFIFO_ASYNC", "1");
    // Its dependencies (d3d11, XAudio2, XInput, d3dcompiler) are system DLLs.
    HMODULE m = LoadLibraryExW(g_paths.dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m) {
        g_gameError = "The game could not be loaded (error " + std::to_string(GetLastError()) + ").";
        return false;
    }
    auto api = (GameApiFn)(void *)GetProcAddress(m, "breakdown_game_api");
    auto prepare = (GamePrepareFn)(void *)GetProcAddress(m, "breakdown_game_prepare");
    g_gameRun = (GameRunFn)(void *)GetProcAddress(m, "breakdown_game_run");
    if (!api || !prepare || !g_gameRun || api() != kGameApi) {
        g_gameError = "The built game does not match this launcher. Rebuild it.";
        g_gameRun = nullptr;
        return false;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[64];
    swprintf(name, 64, L"game-%04d%02d%02d-%02d%02d%02d.log",
             t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    g_gameLog = Join(g_paths.logs, name);
    // The game resolves game_files\ against its working directory.
    if (prepare(g_paths.work.c_str(), g_gameLog.c_str()) != 0) {
        g_gameError = "The game could not start. Details: " + Utf8(g_gameLog);
        g_gameRun = nullptr;
        return false;
    }
    return true;
}

// ── The build ───────────────────────────────────────────────────

// Runs build_from_iso.py and collects its progress lines: STAGE <key> <text>,
// PROGRESS <pct> <detail>, DONE <path>, ERROR <message> (then indented
// context). The whole output also goes to logs\build-<time>.log.
class Build {
public:
    std::mutex lock;
    std::string stage, stageText = "Starting", detail;
    float progress = 0.f;
    std::vector<std::string> errors;
    std::vector<std::string> seen;
    bool done = false, failed = false;
    std::wstring logPath;

    void Start()
    {
        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t name[64];
        swprintf(name, 64, L"build-%04d%02d%02d-%02d%02d%02d.log",
                 t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        logPath = Join(g_paths.logs, name);

        if (!FileExists(g_paths.python) || !FileExists(g_paths.script)) {
            Fail("The build tools are missing from the tools folder next to Breakdown.exe.");
            return;
        }
        SECURITY_ATTRIBUTES sa = { sizeof sa, nullptr, TRUE };
        HANDLE rd, wr;
        if (!CreatePipe(&rd, &wr, &sa, 0)) { Fail("Could not start the build (pipe)."); return; }
        SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

        std::wstring cmd = L"\"" + g_paths.python + L"\" -u \"" + g_paths.script + L"\" --iso \"" +
                           g_isoPath + L"\" --work \"" + g_paths.work + L"\" --bundle \"" +
                           g_paths.tools + L"\"";
        STARTUPINFOW si = {};
        si.cb = sizeof si;
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = wr;
        si.hStdError = wr;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        PROCESS_INFORMATION pi = {};
        std::vector<wchar_t> buf(cmd.begin(), cmd.end());
        buf.push_back(0);
        BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE,
                                 CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi);
        CloseHandle(wr);
        if (ok) {
            // The build and everything it starts (zig, cmake, ninja) end with
            // this launcher: the job closes with the process.
            static HANDLE job;
            if (!job) {
                job = CreateJobObjectW(nullptr, nullptr);
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim = {};
                lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                if (job) SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim);
            }
            if (job) AssignProcessToJobObject(job, pi.hProcess);
            ResumeThread(pi.hThread);
        }
        if (!ok) {
            CloseHandle(rd);
            Fail("Could not start the build (error " + std::to_string(GetLastError()) + ").");
            return;
        }
        Log("build started: %s", Utf8(cmd).c_str());
        CloseHandle(pi.hThread);
        std::thread([this, rd, proc = pi.hProcess] { Reader(rd, proc); }).detach();
    }

private:
    void Fail(const std::string &msg)
    {
        std::lock_guard<std::mutex> g(lock);
        failed = true;
        errors.push_back(msg);
        Log("build: %s", msg.c_str());
    }

    void Reader(HANDLE rd, HANDLE proc)
    {
        FILE *log = _wfopen(logPath.c_str(), L"wb");
        std::string pending;
        char buf[4096];
        DWORD n;
        while (ReadFile(rd, buf, sizeof buf, &n, nullptr) && n > 0) {
            if (log) { fwrite(buf, 1, n, log); fflush(log); }
            pending.append(buf, n);
            size_t nl;
            while ((nl = pending.find('\n')) != std::string::npos) {
                std::string line = pending.substr(0, nl);
                pending.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                OnLine(line);
            }
        }
        CloseHandle(rd);
        WaitForSingleObject(proc, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(proc, &code);
        CloseHandle(proc);
        if (log) fclose(log);
        std::lock_guard<std::mutex> g(lock);
        if (!done && !failed) {
            failed = true;
            errors.push_back("The build stopped unexpectedly (exit " + std::to_string(code) + ").");
        }
        Log("build finished: exit %lu, %s", code, done ? "done" : "failed");
    }

    void OnLine(const std::string &line)
    {
        std::lock_guard<std::mutex> g(lock);
        auto rest = [&](size_t from) { return from < line.size() ? line.substr(from) : std::string(); };
        if (line.rfind("STAGE ", 0) == 0) {
            std::string r = rest(6);
            size_t sp = r.find(' ');
            stage = r.substr(0, sp);
            stageText = sp == std::string::npos ? stage : r.substr(sp + 1);
            seen.push_back(stage);
            progress = 0.f;
            detail.clear();
        } else if (line.rfind("PROGRESS ", 0) == 0) {
            std::string r = rest(9);
            size_t sp = r.find(' ');
            progress = (float)atof(r.substr(0, sp).c_str()) / 100.f;
            detail = sp == std::string::npos ? std::string() : r.substr(sp + 1);
        } else if (line.rfind("DONE ", 0) == 0) {
            done = true;
        } else if (line.rfind("ERROR ", 0) == 0) {
            failed = true;
            errors.push_back(rest(6));
        } else if (failed && line.rfind("  ", 0) == 0) {
            errors.push_back(line.substr(2));
            if (errors.size() > 14) errors.erase(errors.begin() + 1);
        }
    }
};

// ── Moving the recompiled game ──────────────────────────────────

// What a work folder holds: everything the build and the game write there.
// Only these are ever removed from an old folder, so a folder the player
// chose keeps anything else they put in it.
static const wchar_t *const kWorkEntries[] = {
    L"build", L"game_files", L"project", L"stamps", L"toolkit", L"zig-cache", L"zig-toolchain",
    L"ready.txt", L"xbox_kernel.log", L"icall_targets.dump",
};
// zig's compile cache only speeds up a rebuild; it is not copied.
static const wchar_t *kNotCopied = L"zig-cache";
// A fresh build needs about 2.7 GB (2.1 GB of it the extracted disc).
static const unsigned long long kBuildBytes = 3000000000ULL;

// Removes a folder that should now be empty. Windows deletes a file only when
// the last handle on it closes, and an antivirus scan or the search indexer
// often still holds a file just deleted, so for a moment the folder is "not
// empty". On HeroGame the old 2.3 GB copy's folder was left behind, empty,
// this way. Retried for up to two seconds; a folder that still holds anything
// else is left alone.
static bool RemoveEmptyFolder(const std::wstring &p)
{
    for (int i = 0; i < 20; i++) {
        if (RemoveDirectoryW(p.c_str()) || !DirExists(p)) return true;
        if (GetLastError() != ERROR_DIR_NOT_EMPTY && GetLastError() != ERROR_SHARING_VIOLATION) return false;
        Sleep(100);
    }
    return false;
}

// Deletes a file or a folder and everything in it. A link (junction or
// symlink) is removed itself, never followed.
static bool RemoveTree(const std::wstring &p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return true;
    if (a & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(p.c_str(), a & ~FILE_ATTRIBUTE_READONLY);
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) return DeleteFileW(p.c_str()) != 0;
    if (!(a & FILE_ATTRIBUTE_REPARSE_POINT)) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(Join(p, L"*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L".."))
                    RemoveTree(Join(p, fd.cFileName));
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    return RemoveEmptyFolder(p);
}

struct FileItem { std::wstring rel; unsigned long long size; bool dir; };

// Everything under `root` but zig-cache, folders first. Links are skipped.
static void ListWork(const std::wstring &root, const std::wstring &rel, std::vector<FileItem> &out)
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(Join(root, rel), L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring name = fd.cFileName;
        if (name == L"." || name == L".." || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (rel.empty() && _wcsicmp(name.c_str(), kNotCopied) == 0) continue;
        std::wstring r = rel.empty() ? name : Join(rel, name);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            out.push_back({ r, 0, true });
            ListWork(root, r, out);
        } else {
            out.push_back({ r, ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow, false });
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static unsigned long long WorkBytes(const std::wstring &root)
{
    std::vector<FileItem> items;
    ListWork(root, L"", items);
    unsigned long long n = 0;
    for (auto &i : items) n += i.size;
    return n;
}

// Copies the recompiled game into a newly chosen folder, in the launch after
// the choice (so nothing has loaded the game DLL from the old folder yet),
// checks every file, and removes the old copy only if the player asks. The
// same copy-never-move rule as the PS1 launchers.
class CopyJob {
public:
    enum State { Copying, Copied, Removing, Removed, Failed };
    std::mutex lock;
    State state = Copying;
    std::wstring from, to;
    unsigned long long total = 0, done = 0, oldBytes = 0;
    std::string current, error;

    void Start(const std::wstring &src, const std::wstring &dst)
    {
        from = src;
        to = dst;
        std::thread([this] { Copy(); }).detach();
    }

    void RemoveOld()
    {
        { std::lock_guard<std::mutex> g(lock); state = Removing; }
        std::thread([this] {
            // Only what a build put there, then the folder if that left it empty.
            for (const wchar_t *e : kWorkEntries) RemoveTree(Join(from, e));
            bool gone = RemoveEmptyFolder(from);
            Log("old copy removed: %s%s", Utf8(from).c_str(), gone ? "" : " (the folder stays: something else is in it)");
            std::lock_guard<std::mutex> g(lock);
            state = Removed;
        }).detach();
    }

private:
    unsigned long long fileBase = 0;

    static DWORD CALLBACK Progress(LARGE_INTEGER, LARGE_INTEGER copied, LARGE_INTEGER, LARGE_INTEGER, DWORD,
                                   DWORD, HANDLE, HANDLE, LPVOID self)
    {
        CopyJob *j = (CopyJob *)self;
        std::lock_guard<std::mutex> g(j->lock);
        j->done = j->fileBase + (unsigned long long)copied.QuadPart;
        return PROGRESS_CONTINUE;
    }

    void Fail(const std::string &msg)
    {
        Log("copy failed: %s", msg.c_str());
        // Take back what this copy put in the new folder; the old one is untouched.
        for (const wchar_t *e : kWorkEntries) RemoveTree(Join(to, e));
        RemoveEmptyFolder(to);
        std::lock_guard<std::mutex> g(lock);
        error = msg;
        state = Failed;
    }

    void Copy()
    {
        std::vector<FileItem> items;
        ListWork(from, L"", items);
        unsigned long long bytes = 0;
        for (auto &i : items) bytes += i.size;
        {
            std::lock_guard<std::mutex> g(lock);
            total = bytes;
        }
        oldBytes = bytes;
        Log("copying %zu items, %llu bytes: %s -> %s", items.size(), bytes, Utf8(from).c_str(), Utf8(to).c_str());
        std::string e = PrepareFolder(to);
        if (!e.empty()) return Fail(e);
        unsigned long long free = FreeBytes(to);
        if (free < bytes + 64000000ULL)
            return Fail("The drive has " + Gigabytes(free) + " free; the game needs " + Gigabytes(bytes) + ".");
        for (auto &i : items) {
            std::wstring dst = Join(to, i.rel);
            if (i.dir) {
                if (!CreateDirectoryW(dst.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
                    return Fail("Could not create " + Utf8(dst) + " (error " + std::to_string(GetLastError()) + ").");
                continue;
            }
            {
                std::lock_guard<std::mutex> g(lock);
                current = Utf8(i.rel);
            }
            if (!CopyFileExW(Join(from, i.rel).c_str(), dst.c_str(), Progress, this, nullptr, 0))
                return Fail("Could not copy " + Utf8(i.rel) + " (error " + std::to_string(GetLastError()) + ").");
            fileBase += i.size;
        }
        // Check the copy before anything relies on it.
        for (auto &i : items) {
            if (i.dir) continue;
            WIN32_FILE_ATTRIBUTE_DATA d;
            if (!GetFileAttributesExW(Join(to, i.rel).c_str(), GetFileExInfoStandard, &d) ||
                (((unsigned long long)d.nFileSizeHigh << 32) | d.nFileSizeLow) != i.size)
                return Fail("The copy of " + Utf8(i.rel) + " does not match the original.");
        }
        Log("copy checked: %llu bytes", bytes);
        std::lock_guard<std::mutex> g(lock);
        done = total;
        state = Copied;
    }
};

// ── Look ────────────────────────────────────────────────────────

// Breakdown is a first-person brawler in white-and-steel corridors: a dark
// steel field with a hot amber impact colour, the colour the honeycomb cells
// flash when they are punched. The title is Times New Roman in white with a
// red trim, like the game's own logo.
namespace Theme {
const ImVec4 Bg(0.07f, 0.08f, 0.10f, 1.f), Text(0.93f, 0.94f, 0.96f, 1.f),
    Dim(0.62f, 0.66f, 0.72f, 1.f), Steel(0.40f, 0.48f, 0.58f, 1.f), Impact(1.00f, 0.58f, 0.18f, 1.f),
    ImpactHot(1.00f, 0.92f, 0.72f, 1.f), Warn(1.00f, 0.76f, 0.30f, 1.f), Error(1.00f, 0.42f, 0.38f, 1.f),
    TrimRed(0.86f, 0.08f, 0.08f, 1.f),
    // Buttons as in the PS1 recomp launchers: lighter than the field.
    Btn(0.22f, 0.24f, 0.27f, 1.f), BtnHov(0.34f, 0.37f, 0.41f, 1.f), BtnAct(0.48f, 0.52f, 0.57f, 1.f),
    Border(0.45f, 0.48f, 0.52f, 1.f);
ImFont *Body, *Small, *Title, *Subtitle, *Ui;
float Scale = 1.f;

ImU32 Col(ImVec4 c, float alpha = 1.f)
{
    c.w *= alpha;
    return ImGui::GetColorU32(c);
}

// No font ships with the launcher (fonts are not ours to redistribute); use an
// installed face, ImGui's built-in one as the last resort.
void LoadFonts(float scale)
{
    ImGuiIO &io = ImGui::GetIO();
    wchar_t win[MAX_PATH];
    GetWindowsDirectoryW(win, MAX_PATH);
    const wchar_t *faces[] = { L"segoeuib.ttf", L"arialbd.ttf", L"tahomabd.ttf", L"tahoma.ttf" };
    for (const wchar_t *face : faces) {
        std::wstring p = Join(Join(win, L"Fonts"), face);
        if (!FileExists(p)) continue;
        std::string u = Utf8(p);
        Body = io.Fonts->AddFontFromFileTTF(u.c_str(), 20.f * scale);
        Small = io.Fonts->AddFontFromFileTTF(u.c_str(), 15.f * scale);
        Subtitle = io.Fonts->AddFontFromFileTTF(u.c_str(), 40.f * scale);
        Ui = io.Fonts->AddFontFromFileTTF(u.c_str(), 26.f * scale);
        // The title face is Times New Roman, which every Windows install has.
        std::wstring serif = Join(Join(win, L"Fonts"), L"timesbd.ttf");
        Title = io.Fonts->AddFontFromFileTTF(Utf8(FileExists(serif) ? serif : p).c_str(), 104.f * scale);
        if (Body && Small && Subtitle && Ui && Title) return;
    }
    ImFontConfig cfg;
    cfg.SizePixels = 13.f * scale;
    Body = Small = Title = Subtitle = Ui = io.Fonts->AddFontDefault(&cfg);
}

void Push()
{
    ImGui::PushStyleColor(ImGuiCol_WindowBg, Bg);
    ImGui::PushStyleColor(ImGuiCol_Text, Text);
    ImGui::PushStyleColor(ImGuiCol_Button, Btn);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, BtnHov);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, BtnAct);
    ImGui::PushStyleColor(ImGuiCol_Border, Border);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, Btn);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, Impact);
    ImGui::PushStyleColor(ImGuiCol_NavCursor, TrimRed);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3.f * Scale);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(14.f * Scale, 9.f * Scale));
}

void Pop()
{
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(9);
}

// A full-window, undecorated page to draw a screen into.
bool BeginPage(const char *id)
{
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    return ImGui::Begin(id, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                                         ImGuiWindowFlags_NoBringToFrontOnFocus);
}

void CentredText(const std::string &text, ImVec4 colour, ImFont *font = nullptr)
{
    if (font) ImGui::PushFont(font);
    float wrap = ImGui::GetWindowWidth() - 48.f * Scale;
    float w = ImGui::CalcTextSize(text.c_str()).x;
    if (w <= wrap) {
        ImGui::SetCursorPosX((ImGui::GetWindowWidth() - w) * 0.5f);
        ImGui::TextColored(colour, "%s", text.c_str());
    } else {
        ImGui::SetCursorPosX(24.f * Scale);
        ImGui::PushTextWrapPos(24.f * Scale + wrap);
        ImGui::TextColored(colour, "%s", text.c_str());
        ImGui::PopTextWrapPos();
    }
    if (font) ImGui::PopFont();
}

bool CentredButton(const char *label, float width, float height = 0.f)
{
    width *= Scale;
    ImGui::SetCursorPosX((ImGui::GetWindowWidth() - width) * 0.5f);
    return ImGui::Button(label, ImVec2(width, height * Scale));
}

// Centred text with a coloured trim: the text drawn in the trim colour at
// points around it, then the text itself on top.
void TrimmedText(const char *text, ImVec4 core, ImVec4 trim, ImFont *font, float thickness)
{
    ImGui::PushFont(font);
    ImVec2 size = ImGui::CalcTextSize(text);
    ImGui::SetCursorPosX(fmaxf(0.f, (ImGui::GetWindowWidth() - size.x) * 0.5f));
    ImVec2 o = ImGui::GetCursorScreenPos();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImU32 t = Col(trim);
    for (float r = 1.f; r <= thickness * Scale; r += 1.f)
        for (int i = 0; i < 16; i++) {
            float a = 6.2831853f * i / 16.f;
            dl->AddText(ImVec2(o.x + cosf(a) * r, o.y + sinf(a) * r), t, text);
        }
    dl->AddText(o, Col(core), text);
    ImGui::Dummy(size);   // the draw list does not move the cursor
    ImGui::PopFont();
}

// BREAKDOWN with the red trim, and "Recompilation" under it. The serif's
// capitals sit high in a tall line; pull the second line up so the two read
// as one logo.
void Logo(ImVec4 subtitle)
{
    TrimmedText("BREAKDOWN", Text, TrimRed, Title, 3.f);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 14.f * Scale);
    CentredText("Recompilation", subtitle, Subtitle);
}

void Gap(float h) { ImGui::Dummy(ImVec2(0.f, h * Scale)); }
} // namespace Theme

// The splash backdrop: a faint honeycomb, and every so often a cell is
// "punched". The struck cell flashes hot and dents inward; the shock runs
// outward ring by ring, each ring later and weaker; everything fades back.
class Honeycomb {
    struct Hit { int q, r; float age, strength; };
    std::vector<Hit> hits;
    std::mt19937 rng{ std::random_device{}() };
    float nextHit = 0.4f;

    static constexpr float CellRadius = 34.f;   // centre to corner, before DPI scale
    static constexpr float HitMinGap = 0.55f, HitMaxGap = 1.6f;
    static constexpr int ShockRings = 3;
    static constexpr float RingDelay = 0.07f, RingFalloff = 0.45f;
    static constexpr float Rise = 0.05f, Fade = 0.9f, GridAlpha = 0.10f;

    float Rand() { return std::uniform_real_distribution<float>(0.f, 1.f)(rng); }

    static int HexDistance(int q1, int r1, int q2, int r2)
    {
        // odd-r offset -> cube coordinates
        int x1 = q1 - (r1 - (r1 & 1)) / 2, z1 = r1, y1 = -x1 - z1;
        int x2 = q2 - (r2 - (r2 & 1)) / 2, z2 = r2, y2 = -x2 - z2;
        return (abs(x1 - x2) + abs(y1 - y2) + abs(z1 - z2)) / 2;
    }

    static ImVec2 Corner(ImVec2 c, float radius, int i)
    {
        float a = 3.14159265f / 180.f * (60.f * i - 30.f);
        return ImVec2(c.x + radius * cosf(a), c.y + radius * sinf(a));
    }

    static void Hexagon(ImDrawList *dl, ImVec2 c, float radius, ImU32 col, float thickness)
    {
        for (int i = 0; i < 6; i++)
            dl->AddLine(Corner(c, radius, i), Corner(c, radius, (i + 1) % 6), col, thickness);
    }

    static void HexagonFilled(ImDrawList *dl, ImVec2 c, float radius, ImU32 col)
    {
        for (int i = 0; i < 6; i++)
            dl->AddTriangleFilled(c, Corner(c, radius, i), Corner(c, radius, (i + 1) % 6), col);
    }

public:
    void Draw(ImDrawList *dl, ImVec2 origin, ImVec2 size)
    {
        float dt = ImGui::GetIO().DeltaTime;
        dt = dt < 0.f ? 0.f : dt > 0.1f ? 0.1f : dt;
        float radius = CellRadius * Theme::Scale;
        float w = sqrtf(3.f) * radius, h = 1.5f * radius;   // pointy-top hexes
        int cols = (int)(size.x / w) + 2, rows = (int)(size.y / h) + 2;

        for (size_t i = hits.size(); i-- > 0;) {
            hits[i].age += dt;
            if (hits[i].age > ShockRings * RingDelay + Rise + Fade * 2.f) hits.erase(hits.begin() + i);
        }
        nextHit -= dt;
        if (nextHit <= 0.f && cols > 0 && rows > 0) {
            hits.push_back({ (int)(Rand() * cols), (int)(Rand() * rows), 0.f, 0.75f + Rand() * 0.25f });
            nextHit = HitMinGap + Rand() * (HitMaxGap - HitMinGap);
        }

        std::map<std::pair<int, int>, float> glow;
        for (const Hit &hit : hits)
            for (int dq = -ShockRings; dq <= ShockRings; dq++)
                for (int dr = -ShockRings; dr <= ShockRings; dr++) {
                    int q = hit.q + dq, r = hit.r + dr;
                    int d = HexDistance(hit.q, hit.r, q, r);
                    if (d > ShockRings) continue;
                    float t = hit.age - d * RingDelay;
                    if (t <= 0.f) continue;
                    float env = t < Rise ? t / Rise : expf(-(t - Rise) / Fade * 3.f);
                    float v = hit.strength * powf(RingFalloff, (float)d) * env;
                    float &g = glow[{ q, r }];
                    g = fminf(1.f, g + v);
                }

        ImU32 grid = Theme::Col(Theme::Steel, GridAlpha);
        for (int r = -1; r < rows; r++)
            for (int q = -1; q < cols; q++) {
                ImVec2 c(origin.x + q * w + ((r & 1) ? w * 0.5f : 0.f), origin.y + r * h);
                Hexagon(dl, c, radius * 0.94f, grid, 1.4f * Theme::Scale);
                auto it = glow.find({ q, r });
                if (it == glow.end() || it->second <= 0.01f) continue;
                float g = it->second, k = fminf(1.f, g * 1.3f);
                // Amber to white-hot with the glow; a smaller inner hexagon
                // reads as the cell denting in.
                ImVec4 fill(Theme::Impact.x + (Theme::ImpactHot.x - Theme::Impact.x) * k,
                            Theme::Impact.y + (Theme::ImpactHot.y - Theme::Impact.y) * k,
                            Theme::Impact.z + (Theme::ImpactHot.z - Theme::Impact.z) * k, 1.f);
                HexagonFilled(dl, c, radius * 0.90f, Theme::Col(fill, g * 0.55f));
                HexagonFilled(dl, c, radius * (0.90f - 0.25f * g), Theme::Col(Theme::Bg, g * 0.45f));
                Hexagon(dl, c, radius * 0.94f, Theme::Col(Theme::Impact, fminf(1.f, g * 1.4f)),
                        2.2f * Theme::Scale);
            }
    }
};

// ── Screens ─────────────────────────────────────────────────────

enum class Screen { Iso, Location, Build, Copy, Splash, Restarting };
static Screen g_screen;
static Build *g_build;
static CopyJob *g_copy;
static Honeycomb g_honeycomb;
static char g_isoInput[2048];
static std::string g_isoProblem;
static bool g_playRequested, g_focusPlay = true;

static void BrowseForIso(HWND owner)
{
    wchar_t file[MAX_PATH * 4] = L"";
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"Xbox disc image (*.iso)\0*.iso\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH * 4;
    ofn.lpstrTitle = L"Choose your Breakdown disc image";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        snprintf(g_isoInput, sizeof g_isoInput, "%s", Utf8(file).c_str());
        g_isoProblem.clear();
    }
}

static void StartBuild()
{
    delete g_build;   // a finished, failed build only; a running one is never replaced
    g_build = new Build();
    g_build->Start();
    g_screen = Screen::Build;
}

// The folder a chosen folder means for the recompiled game. A folder the
// player picks gets its own BreakdownRecomp subfolder, so a drive root or a
// busy folder is not filled with hundreds of files; a folder already called
// that, or one that already holds a build, is used as it is. Choosing the
// data folder itself means the default.
static std::wstring WorkTargetFor(const std::wstring &picked)
{
    std::wstring p = NormalDir(picked);
    if (SamePath(p, g_paths.data)) return DefaultWorkDir();
    size_t s = p.find_last_of(L"\\/");
    std::wstring name = s == std::wstring::npos ? p : p.substr(s + 1);
    if (_wcsicmp(name.c_str(), L"BreakdownRecomp") == 0 || FileExists(Join(p, L"ready.txt")) ||
        DirExists(Join(p, L"game_files")))
        return p;
    return Join(p, L"BreakdownRecomp");
}

// Can the recompiled game's folder be used right now? A folder on a drive
// that is not connected (a USB disk) cannot.
static bool WorkDirAvailable() { return DirExists(WorkDir()) || FreeBytes(WorkDir()) > 0; }

// ── First build: where the recompiled game goes ──
static std::wstring g_locChoice;
static std::string g_locProblem, g_locNote;
static bool g_locFocus;

static void EnterLocation(const std::string &note = {})
{
    g_locChoice = WorkDirAvailable() ? WorkDir() : DefaultWorkDir();
    g_locProblem.clear();
    g_locNote = note;
    g_locFocus = true;
    g_screen = Screen::Location;
}

// After the disc: ask where the build goes the first time, or again when the
// chosen folder's drive is gone; otherwise build.
static void BuildOrAskWhere()
{
    if (!g_workAsked) EnterLocation();
    else if (!WorkDirAvailable())
        EnterLocation("The folder chosen for the recompiled game is not available: " + Utf8(WorkDir()) +
                      ". Connect its drive, or choose another folder.");
    else StartBuild();
}

static void DrawIso(HWND hwnd)
{
    using namespace Theme;
    if (BeginPage("##iso")) {
        ImGui::SetCursorPosY(ImGui::GetWindowHeight() * 0.20f);
        Logo(Dim);
        Gap(36);
        CentredText("To begin, choose your Breakdown (USA) Xbox disc image (.iso).", Text);
        CentredText("The game is rebuilt from your own disc on this computer. Nothing is downloaded.", Dim, Small);
        Gap(20);

        float fieldW = fminf(640.f * Scale, ImGui::GetWindowWidth() - 80.f * Scale);
        ImGui::SetCursorPosX((ImGui::GetWindowWidth() - fieldW) * 0.5f);
        ImGui::SetNextItemWidth(fieldW - 130.f * Scale);
        ImGui::InputTextWithHint("##isopath", "C:\\path\\to\\Breakdown (USA).iso", g_isoInput, sizeof g_isoInput);
        ImGui::SameLine();
        if (ImGui::Button("Browse...", ImVec2(120.f * Scale, 0.f))) BrowseForIso(g_frame);

        Gap(14);
        if (CentredButton("Continue", 220.f)) {
            std::wstring p = Trim(Wide(g_isoInput));
            g_isoProblem = ValidateIso(p);
            if (g_isoProblem.empty()) {
                g_isoPath = FullPath(p);
                SaveSettings();
                Log("disc image chosen: %s", Utf8(g_isoPath).c_str());
                BuildOrAskWhere();
            }
        }
        if (!g_isoProblem.empty()) {
            Gap(8);
            CentredText(g_isoProblem, Error);
        }
    }
    ImGui::End();
}

static void DrawBuild()
{
    using namespace Theme;
    static const std::pair<const char *, const char *> stages[] = {
        { "extract", "Extract the game from your disc" },
        { "stage", "Prepare the recompiler" },
        { "analyse", "Read the game executable" },
        { "lift", "Recompile the game code" },
        { "fix", "Apply fixes" },
        { "compile", "Compile" },
        { "ready", "Ready" },
    };
    bool again = false, choose = false, where = false, done = false;
    if (BeginPage("##build")) {
        std::lock_guard<std::mutex> g(g_build->lock);
        float w = ImGui::GetWindowWidth();
        float col = fminf(620.f * Scale, w - 80.f * Scale), x = (w - col) * 0.5f;
        bool failed = g_build->failed;
        done = g_build->done;
        ImGui::SetCursorPosY(ImGui::GetWindowHeight() * 0.12f);
        TrimmedText("BREAKDOWN", Text, TrimRed, Title, 3.f);
        CentredText(failed ? "The build did not finish" : "Building the game from your disc", failed ? Error : Dim);
        CentredText("This happens once. Later launches go straight to the menu.", Dim, Small);
        Gap(26);

        for (auto &s : stages) {
            bool current = g_build->stage == s.first && !failed && !done;
            bool seen = false;
            for (auto &k : g_build->seen) seen |= k == s.first;
            bool finished = (seen && !current) || done;
            ImGui::SetCursorPosX(x);
            ImGui::TextColored(current ? Impact : finished ? Text : Dim, "%s  %s",
                               finished ? "+" : current ? ">" : "-", s.second);
        }
        Gap(18);
        ImGui::SetCursorPosX(x);
        if (!failed) {
            ImGui::ProgressBar(done ? 1.f : g_build->progress, ImVec2(col, 0.f),
                               done ? "Done" : g_build->stageText.c_str());
            ImGui::SetCursorPosX(x);
            ImGui::PushFont(Small);
            std::string d = g_build->detail.size() > 90 ? g_build->detail.substr(0, 90) + "..." : g_build->detail;
            ImGui::TextColored(Dim, "%s", d.c_str());
            ImGui::PopFont();
        } else {
            ImGui::PushFont(Small);
            for (auto &e : g_build->errors) {
                ImGui::SetCursorPosX(x);
                ImGui::PushTextWrapPos(x + col);
                ImGui::TextColored(Error, "%s", e.c_str());
                ImGui::PopTextWrapPos();
            }
            Gap(8);
            ImGui::SetCursorPosX(x);
            ImGui::PushTextWrapPos(x + col);
            ImGui::TextColored(Dim, "Full log: %s", Utf8(g_build->logPath).c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopFont();
            Gap(14);
            again = CentredButton("Try again", 340.f);
            Gap(6);
            choose = CentredButton("Choose a different disc image", 340.f);
            Gap(6);
            where = CentredButton("Build in a different folder", 340.f);
        }
    }
    ImGui::End();

    // Acted on outside the lock: StartBuild replaces the build it guards.
    if (done) g_screen = Screen::Restarting;
    else if (again) StartBuild();
    else if (where) EnterLocation();
    else if (choose) {
        g_isoPath.clear();
        SaveSettings();
        g_isoProblem.clear();
        g_screen = Screen::Iso;
    }
}

// One line: the folder, then how much room its drive has.
static void FolderLine(float x, float w, const std::wstring &dir, bool isDefault)
{
    using namespace Theme;
    ImGui::SetCursorPosX(x);
    ImGui::PushTextWrapPos(x + w);
    ImGui::TextColored(Text, "%s%s", Utf8(dir).c_str(), isDefault ? "  (default)" : "");
    ImGui::PopTextWrapPos();
    ImGui::SetCursorPosX(x);
    ImGui::PushFont(Small);
    unsigned long long free = FreeBytes(dir);
    std::wstring root = NormalDir(dir).substr(0, 3);
    if (free) ImGui::TextColored(Dim, "%s has %s free.", Utf8(root).c_str(), Gigabytes(free).c_str());
    else ImGui::TextColored(Warn, "That drive is not available.");
    ImGui::PopFont();
}

static void DrawLocation()
{
    using namespace Theme;
    if (BeginPage("##location")) {
        bool picking = PickingFolder();   // the folder dialog is open: nothing here until it closes
        if (picking) ImGui::BeginDisabled();
        float w = fminf(640.f * Scale, ImGui::GetWindowWidth() - 80.f * Scale);
        float x = (ImGui::GetWindowWidth() - w) * 0.5f;
        ImGui::SetCursorPosY(ImGui::GetWindowHeight() * 0.16f);
        Logo(Dim);
        Gap(30);
        CentredText("Where should the recompiled game go?", Text);
        CentredText("Breakdown is rebuilt from your disc into this folder, about 3 GB, and runs from there.",
                    Dim, Small);
        CentredText("Your saved games are kept separately (see Options).", Dim, Small);
        if (!g_locNote.empty()) {
            Gap(8);
            CentredText(g_locNote, Warn, Small);
        }
        Gap(20);

        FolderLine(x, w, g_locChoice, SamePath(g_locChoice, DefaultWorkDir()));
        Gap(8);
        ImGui::SetCursorPosX(x);
        if (ImGui::Button("Choose folder..."))
            PickFolder(g_frame, L"Choose where the recompiled game goes", PickFor::Location);
        std::wstring picked;
        if (TakePickedFolder(PickFor::Location, picked) && !picked.empty()) {
            g_locChoice = WorkTargetFor(picked);
            g_locProblem.clear();
        }
        if (!SamePath(g_locChoice, DefaultWorkDir())) {
            ImGui::SameLine();
            if (ImGui::Button("Use default")) { g_locChoice = DefaultWorkDir(); g_locProblem.clear(); }
        }

        Gap(22);
        bool go = CentredButton("Continue", 220.f);
        // Continue is selected on arrival, as Play is on the menu, so a pad's
        // first press does not land on whatever is nearest.
        if (g_locFocus) { ImGui::SetItemDefaultFocus(); ImGui::SetKeyboardFocusHere(-1); g_locFocus = false; }
        if (go) {
            std::wstring t = g_locChoice;
            g_locProblem = PrepareFolder(t);
            bool built = g_locProblem.empty() && BuildReadyIn(t);
            if (g_locProblem.empty() && !built && FreeBytes(t) < kBuildBytes)
                g_locProblem = "That drive has " + Gigabytes(FreeBytes(t)) + " free; the build needs about 3 GB.";
            if (g_locProblem.empty()) {
                g_workDir = StoredWorkDir(t);
                g_workAsked = true;
                ApplyWorkPaths();
                SaveSettings();
                Log("recompiled game folder: %s%s", Utf8(WorkDir()).c_str(), built ? " (already built)" : "");
                // A folder that already holds this release's build is used as it is.
                if (built) g_screen = Screen::Restarting;
                else StartBuild();
            }
        }
        if (!g_locProblem.empty()) {
            Gap(8);
            CentredText(g_locProblem, Error);
        }
        if (picking) ImGui::EndDisabled();
    }
    ImGui::End();
}

static void DrawCopy()
{
    using namespace Theme;
    CopyJob::State state;
    std::string error, current;
    float progress;
    {
        std::lock_guard<std::mutex> g(g_copy->lock);
        state = g_copy->state;
        error = g_copy->error;
        current = g_copy->current;
        progress = g_copy->total ? (float)((double)g_copy->done / (double)g_copy->total) : 0.f;
    }
    // The copy is checked: from here the new folder is the one in use, and a
    // closed window must not copy again on the next launch.
    if (state != CopyJob::Copying && state != CopyJob::Failed && !g_copyFrom.empty()) {
        g_copyFrom.clear();
        SaveSettings();
    }
    bool remove = false, keep = false, back = false;
    static int shown = -1;   // the state last drawn: its first button is selected when it changes
    if (BeginPage("##copy")) {
        float w = fminf(640.f * Scale, ImGui::GetWindowWidth() - 80.f * Scale);
        float x = (ImGui::GetWindowWidth() - w) * 0.5f;
        ImGui::SetCursorPosY(ImGui::GetWindowHeight() * 0.14f);
        TrimmedText("BREAKDOWN", Text, TrimRed, Title, 3.f);
        CentredText(state == CopyJob::Failed ? "The recompiled game could not be moved"
                                             : "Moving the recompiled game",
                    state == CopyJob::Failed ? Error : Dim);
        Gap(24);
        ImGui::PushFont(Small);
        ImGui::SetCursorPosX(x);
        ImGui::PushTextWrapPos(x + w);
        ImGui::TextColored(Dim, "From: %s", Utf8(g_copy->from).c_str());
        ImGui::SetCursorPosX(x);
        ImGui::TextColored(Dim, "To: %s", Utf8(g_copy->to).c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        Gap(18);
        ImGui::SetCursorPosX(x);
        switch (state) {
        case CopyJob::Copying:
            ImGui::ProgressBar(progress, ImVec2(w, 0.f), "Copying");
            ImGui::SetCursorPosX(x);
            ImGui::PushFont(Small);
            ImGui::TextColored(Dim, "%s", current.size() > 90 ? (current.substr(0, 90) + "...").c_str() : current.c_str());
            ImGui::PopFont();
            break;
        case CopyJob::Copied:
            ImGui::PushTextWrapPos(x + w);
            ImGui::TextColored(Text, "Copied and checked. The game now runs from the new folder.");
            ImGui::SetCursorPosX(x);
            ImGui::TextColored(Dim, "The old copy (%s) is still in the old folder. Remove it to get the space back?",
                               Gigabytes(g_copy->oldBytes).c_str());
            ImGui::PopTextWrapPos();
            Gap(18);
            remove = CentredButton("Remove the old copy", 340.f);
            if (shown != state) { ImGui::SetItemDefaultFocus(); ImGui::SetKeyboardFocusHere(-1); }
            Gap(6);
            keep = CentredButton("Keep it", 340.f);
            break;
        case CopyJob::Removing:
            ImGui::TextColored(Dim, "Removing the old copy...");
            break;
        case CopyJob::Removed:
            keep = true;   // nothing more to ask
            break;
        case CopyJob::Failed:
            ImGui::PushTextWrapPos(x + w);
            ImGui::TextColored(Error, "%s", error.c_str());
            ImGui::SetCursorPosX(x);
            ImGui::TextColored(Dim, "Nothing was removed. The game keeps running from the old folder.");
            ImGui::PopTextWrapPos();
            Gap(18);
            back = CentredButton("Back", 220.f);
            if (shown != state) { ImGui::SetItemDefaultFocus(); ImGui::SetKeyboardFocusHere(-1); }
            break;
        }
    }
    ImGui::End();
    shown = state;

    if (remove) g_copy->RemoveOld();
    else if (keep) g_screen = Screen::Restarting;
    else if (back) {
        g_workDir = StoredWorkDir(g_copy->from);
        g_copyFrom.clear();
        ApplyWorkPaths();
        SaveSettings();
        g_screen = Screen::Restarting;
    }
}

enum class SplashPage { Main, Options, Mods, About };
static SplashPage g_page = SplashPage::Main;

static void ChooseSaveFolder(HWND owner)
{
    PickFolder(owner, L"Choose the folder for your Breakdown saved games", PickFor::Saves);
}

// Each frame of the Options page: the saves folder, once its dialog closes.
static void TakeSaveFolder()
{
    std::wstring p;
    if (!TakePickedFolder(PickFor::Saves, p) || p.empty()) return;
    g_saveDir = p;
    LoadMods();   // the folder's own mods.ini, if it has one
    SaveSettings();
    Log("save folder chosen: %s", Utf8(g_saveDir).c_str());
}

static void OpenFolder(const std::wstring &dir);

// Options: moving the recompiled game. Choosing a folder only proposes it;
// the player then picks copy (keeps playing as it is), build there (needs the
// disc), or cancel. Either restarts Breakdown, because the running launcher
// has the game DLL loaded from the current folder.
static std::wstring g_moveTarget;
static std::string g_moveProblem;
static bool g_moveAdopt;
static unsigned long long g_moveBytes;

static void ProposeMove(const std::wstring &target)
{
    g_moveTarget.clear();
    g_moveProblem.clear();
    if (SamePath(target, WorkDir())) {
        g_moveProblem = "The recompiled game is already in that folder.";
        return;
    }
    if (PathInside(target, WorkDir()) || PathInside(WorkDir(), target)) {
        g_moveProblem = "Choose a folder that is not inside the current one.";
        return;
    }
    g_moveTarget = target;
    g_moveAdopt = BuildReadyIn(target);
    g_moveBytes = g_moveAdopt ? 0 : WorkBytes(WorkDir());
}

static void ConfirmMove(bool copy)
{
    std::string e = PrepareFolder(g_moveTarget);
    unsigned long long need = g_moveAdopt ? 0 : copy ? g_moveBytes + 64000000ULL : kBuildBytes;
    unsigned long long free = FreeBytes(g_moveTarget);
    if (e.empty() && free < need)
        e = "That drive has " + Gigabytes(free) + " free; this needs about " + Gigabytes(need) + ".";
    if (!e.empty()) { g_moveProblem = e; return; }
    if (copy && !g_moveAdopt) g_copyFrom = WorkDir();
    Log("recompiled game folder: %s -> %s (%s)", Utf8(WorkDir()).c_str(), Utf8(g_moveTarget).c_str(),
        g_moveAdopt ? "use its build" : copy ? "copy" : "build there");
    g_workDir = StoredWorkDir(g_moveTarget);
    g_workAsked = true;
    ApplyWorkPaths();
    SaveSettings();
    g_moveTarget.clear();
    g_screen = Screen::Restarting;
}

static void DrawWorkFolder(float x, float w)
{
    using namespace Theme;
    std::wstring picked;
    if (TakePickedFolder(PickFor::Work, picked) && !picked.empty()) ProposeMove(WorkTargetFor(picked));
    ImGui::SetCursorPosX(x);
    ImGui::TextColored(Text, "Recompiled game folder");
    FolderLine(x, w, WorkDir(), g_workDir.empty());
    Gap(6);
    ImGui::SetCursorPosX(x);
    if (ImGui::Button("Choose folder...##work"))
        PickFolder(g_frame, L"Choose where the recompiled game goes", PickFor::Work);
    ImGui::SameLine();
    if (ImGui::Button("Open folder##work")) OpenFolder(WorkDir());
    if (!g_workDir.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Use default##work")) ProposeMove(DefaultWorkDir());
    }

    if (!g_moveTarget.empty()) {
        Gap(8);
        ImGui::SetCursorPosX(x);
        ImGui::PushTextWrapPos(x + w);
        ImGui::TextColored(Impact, "Move it to %s?", Utf8(g_moveTarget).c_str());
        ImGui::SetCursorPosX(x);
        ImGui::PushFont(Small);
        if (g_moveAdopt) {
            ImGui::TextColored(Dim, "That folder already holds the recompiled game. Breakdown restarts and uses it.");
        } else {
            ImGui::TextColored(Dim, "Copy: Breakdown restarts and copies it there (%s), then offers to remove "
                                    "the old copy. Build: Breakdown restarts and builds it there again from "
                                    "your disc, about 5 minutes; the old copy stays where it is.",
                               Gigabytes(g_moveBytes).c_str());
        }
        ImGui::PopFont();
        ImGui::PopTextWrapPos();
        ImGui::SetCursorPosX(x);
        if (g_moveAdopt) {
            if (ImGui::Button("Use it")) ConfirmMove(false);
        } else {
            if (ImGui::Button("Copy it there")) ConfirmMove(true);
            ImGui::SameLine();
            if (ImGui::Button("Build it there")) ConfirmMove(false);
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel##move")) { g_moveTarget.clear(); g_moveProblem.clear(); }
    }
    if (!g_moveProblem.empty()) {
        ImGui::SetCursorPosX(x);
        ImGui::PushTextWrapPos(x + w);
        ImGui::TextColored(Error, "%s", g_moveProblem.c_str());
        ImGui::PopTextWrapPos();
    }
}

static void OpenFolder(const std::wstring &dir)
{
    CreateDirectoryW(dir.c_str(), nullptr);   // the default exists only after a first game
    ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

static void BackButton()
{
    using namespace Theme;
    Gap(18);
    ImGui::PushFont(Ui);
    if (CentredButton("Back", 200.f, 46.f)) { g_page = SplashPage::Main; g_focusPlay = true; }
    ImGui::PopFont();
}

static void DrawOptions(HWND hwnd)
{
    using namespace Theme;
    float w = fminf(640.f * Scale, ImGui::GetWindowWidth() - 80.f * Scale);
    float x = (ImGui::GetWindowWidth() - w) * 0.5f;
    TakeSaveFolder();

    CentredText("Options", Impact);
    Gap(18);

    ImGui::SetCursorPosX(x);
    ImGui::TextColored(Text, "Brightness");
    ImGui::SetCursorPosX(x);
    ImGui::SetNextItemWidth(w);
    if (ImGui::SliderInt("##brightness", &g_brightness, -50, 50, g_brightness == 0 ? "Original" : "%+d")) {
        SaveSettings();
        WriteMods({ { "BRIGHTNESS", RuntimeBrightness(g_brightness) } });   // see LoadMods
    }
    ImGui::SetCursorPosX(x);
    ImGui::PushTextWrapPos(x + w);
    ImGui::TextColored(Dim, "Original, in the middle, matches the original game. Move left for a "
                            "darker picture, right to brighten the dark parts.");
    ImGui::PopTextWrapPos();

    Gap(20);
    ImGui::SetCursorPosX(x);
    if (ImGui::Checkbox("Full screen", &g_fullscreen)) {
        SetFullscreen(g_fullscreen);
        SaveSettings();
    }
    ImGui::SetCursorPosX(x);
    ImGui::TextColored(Dim, "F11 or Alt+Enter switches at any time, in the game as well.");

    Gap(20);
    ImGui::SetCursorPosX(x);
    ImGui::TextColored(Text, "Saved games folder");
    ImGui::SetCursorPosX(x);
    ImGui::PushTextWrapPos(x + w);
    ImGui::TextColored(g_saveDir.empty() ? Dim : Text, "%s%s", Utf8(SaveDir()).c_str(),
                       g_saveDir.empty() ? "  (default)" : "");
    ImGui::PopTextWrapPos();
    Gap(6);
    ImGui::SetCursorPosX(x);
    if (ImGui::Button("Choose folder...")) ChooseSaveFolder(g_frame);
    ImGui::SameLine();
    if (ImGui::Button("Open folder")) OpenFolder(SaveDir());
    if (!g_saveDir.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Use default")) { g_saveDir.clear(); LoadMods(); SaveSettings(); }
    }
    ImGui::SetCursorPosX(x);
    ImGui::PushTextWrapPos(x + w);
    ImGui::TextColored(Dim, "Saves already made are not moved. To keep them, copy the contents of the "
                            "old folder into the new one.");
    ImGui::PopTextWrapPos();

    Gap(20);
    DrawWorkFolder(x, w);

    BackButton();
}

// Every row of the game's Mods page; see LoadMods. In the game's three groups,
// in a panel that scrolls. One line each: the name, its control on the right,
// and what it does underneath.
static const char *const kLayoutNames[7] = { "Original", "Tidy", "Shooter", "Brawler 3",
                                             "Tidy 2", "Shooter 2", "Brawler 2" };
// From the layout tables in src/recomp_manual.c, in controller buttons.
static const char *const kLayoutAbout[7] = {
    "The buttons as the game shipped them.",
    "B blocks, White is Boost, D-pad down centers the camera. No grenade button.",
    "A jumps, B blocks, White locks on, Black is Boost, the right stick click centers the "
    "camera. No crouch or grenade button.",
    "A jumps, B blocks, Y is Boost, Black punches left, the left stick click crouches (slides "
    "on the run), the right stick click locks on. No center camera.",
    "B blocks, D-pad up is Boost, D-pad down centers the camera.",
    "A jumps, B blocks, White locks on, Black throws a grenade, D-pad up is Boost, D-pad down "
    "centers the camera.",
    "B crouches (slides on the run), White blocks, the left stick click is Boost, D-pad up "
    "throws a grenade, D-pad down centers the camera.",
};
static const char *const kShadowNames[3] = { "Low (original)", "Medium", "High" };

static void DrawMods()
{
    using namespace Theme;
    float w = fminf(700.f * Scale, ImGui::GetWindowWidth() - 60.f * Scale);
    float x0 = (ImGui::GetWindowWidth() - w) * 0.5f;
    float pad = 14.f * Scale, x = pad, iw = w - 2.f * pad - ImGui::GetStyle().ScrollbarSize;
    float cx = x + iw * 0.42f, cw = iw * 0.58f;
    auto name = [&](const char *text) {
        ImGui::SetCursorPosX(x);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(Text, "%s", text);
        ImGui::SameLine(cx);
        ImGui::SetNextItemWidth(cw);
    };
    auto about = [&](const char *text) {
        ImGui::SetCursorPosX(x);
        ImGui::PushFont(Small);
        ImGui::PushTextWrapPos(x + iw);
        ImGui::TextColored(Dim, "%s", text);
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        Gap(6);
    };
    auto section = [&](const char *title) {
        Gap(8);
        ImGui::SetCursorPosX(x);
        ImGui::TextColored(Impact, "%s", title);
        ImGui::SetCursorPosX(x);
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(p, ImVec2(p.x + iw, p.y), Col(Border, 0.6f));
        Gap(6);
    };
    auto toggle = [&](const char *id, int i) {
        bool on = g_mods[i].value != 0;
        char label[32];
        snprintf(label, sizeof label, "%s###%s", on ? "On" : "Off", id);
        if (ImGui::Checkbox(label, &on)) SetMod(i, on ? 1 : 0);
    };
    // A slider in the game page's steps; `text` is what it shows ('%' as "%%").
    auto stepped = [&](const char *id, int i, int step, const char *text) {
        const ModSetting &m = g_mods[i];
        int pos = (m.value - m.min) / step;
        if (ImGui::SliderInt(id, &pos, 0, (m.max - m.min) / step, text)) SetMod(i, m.min + pos * step);
    };
    char t[64];

    CentredText("Mods", Impact);
    CentredText("The same settings as the game's own Mods page (Options, then Mods, on the title screen "
                "or in the pause menu). Changes here apply when you press Play.", Dim, Small);
    Gap(8);

    ImGui::SetCursorPosX(x0);
    float h = ImGui::GetContentRegionAvail().y - 140.f * Scale;
    // Flattened, so the pad moves from row to row across the panel's edge
    // and B still means Back rather than "leave the panel".
    if (ImGui::BeginChild("##mods", ImVec2(w, h), ImGuiChildFlags_NavFlattened)) {
        section("Display");

        int res = g_mods[ModResolution].value;
        int rh = 480 * res, rw = g_mods[ModWidescreen].value ? rh * 16 / 9 : 640 * res;
        snprintf(t, sizeof t, "%dx  (%d x %d)", res, rw, rh);
        name("Resolution");
        stepped("##res", ModResolution, 1, t);
        about("The size the game is drawn at. Higher is sharper and needs a faster graphics card.");

        if (g_mods[ModFrameRate].value <= 30) snprintf(t, sizeof t, "30 fps (original)");
        else snprintf(t, sizeof t, "60 fps");
        name("Frame rate");
        stepped("##fps", ModFrameRate, 30, t);
        about("Gameplay at 60 frames a second instead of the original 30; menus already run at 60. "
              "Smoother, and needs a faster PC, more so at a higher Resolution. Changes apply at once, "
              "in the pause menu too.");

        name("Widescreen");
        toggle("wide", ModWidescreen);
        about("A 16:9 picture in gameplay. Movies and menus stay 4:3.");

        if (g_mods[ModFov].value == 65) snprintf(t, sizeof t, "65 degrees (original)");
        else snprintf(t, sizeof t, "%d degrees", g_mods[ModFov].value);
        name("Field of view");
        stepped("##fov", ModFov, 5, t);
        about("How wide the view is.");

        name("Generated mipmaps");
        toggle("mips", ModMipmaps);
        about("Smooths textures that still shimmer.");

        // Off, 2x, 4x, 8x, 16x: one step per doubling.
        int aniso = 0;
        while ((2 << aniso) <= g_mods[ModAniso].value) aniso++;
        if (aniso == 0) snprintf(t, sizeof t, "Off");
        else snprintf(t, sizeof t, "%dx", 1 << aniso);
        name("Anisotropic filter");
        if (ImGui::SliderInt("##aniso", &aniso, 0, 4, t)) SetMod(ModAniso, 1 << aniso);
        about("Keeps textures sharp at steep angles.");

        ImGui::SetCursorPosX(x);
        ImGui::PushFont(Small);
        ImGui::TextColored(Dim, "Brightness is under Options.");
        ImGui::PopFont();

        section("Effects");

        if (g_mods[ModBloom].value == 100) snprintf(t, sizeof t, "100%%%% (original)");
        else if (g_mods[ModBloom].value == 0) snprintf(t, sizeof t, "Off");
        else snprintf(t, sizeof t, "%d%%%%", g_mods[ModBloom].value);
        name("Bloom");
        stepped("##bloom", ModBloom, 10, t);
        about("The glow around bright lights, from off to twice the original.");

        if (g_mods[ModFogIntensity].value == 100) snprintf(t, sizeof t, "100%%%% (original)");
        else if (g_mods[ModFogIntensity].value == 0) snprintf(t, sizeof t, "Off");
        else snprintf(t, sizeof t, "%d%%%%", g_mods[ModFogIntensity].value);
        name("Fog intensity");
        stepped("##fogi", ModFogIntensity, 5, t);
        about("How much fog can cover a surface.");

        if (g_mods[ModFogDistance].value == 100) snprintf(t, sizeof t, "100%%%% (original)");
        else snprintf(t, sizeof t, "%d%%%%", g_mods[ModFogDistance].value);
        name("Fog distance");
        stepped("##fogd", ModFogDistance, 25, t);
        about("How far away the fog builds up.");

        if (g_mods[ModFogBrightness].value == 0) snprintf(t, sizeof t, "0%%%% (original)");
        else snprintf(t, sizeof t, "%d%%%%", g_mods[ModFogBrightness].value);
        name("Fog brightness");
        stepped("##fogb", ModFogBrightness, 5, t);
        about("Lifts the fog's color toward white.");

        name("Shadow quality");
        stepped("##shadows", ModShadows, 1, kShadowNames[g_mods[ModShadows].value]);
        about("Sharper shadows cast by people: Medium draws them in twice the detail, High in four "
              "times, which needs a faster graphics card. Low is the original.");

        section("Gameplay");

        if (g_mods[ModFastPickups].value <= 100) snprintf(t, sizeof t, "Off (original)");
        else snprintf(t, sizeof t, "%d%%%% speed", g_mods[ModFastPickups].value);
        name("Fast pickups");
        stepped("##pickups", ModFastPickups, 25, t);
        about("Eating, drinking and picking up guns and ammo go up to four times faster. Everything "
              "speeds up while it happens, enemies too.");

        name("Button layout");
        stepped("##layout", ModButtonLayout, 1, kLayoutNames[g_mods[ModButtonLayout].value]);
        about(kLayoutAbout[g_mods[ModButtonLayout].value]);

        name("God mode");
        toggle("god", ModGodMode);
        about("Your health goes back up after each hit. A hit big enough to empty the bar in one go "
              "still kills. Meant for testing.");

        name("Mouse and keyboard");
        toggle("mk", ModMouseKeyboard);
        about("Mouse look and keys; click in the game to take the mouse. A controller works at the "
              "same time.");

        if (g_mods[ModMouseSensitivity].value == 10) snprintf(t, sizeof t, "10 (middle)");
        else snprintf(t, sizeof t, "%d", g_mods[ModMouseSensitivity].value);
        name("Mouse sensitivity");
        stepped("##sens", ModMouseSensitivity, 1, t);
        about("How far the view turns for a mouse move.");

        name("Invert mouse");
        toggle("invert", ModInvertMouse);
        about("Pushing the mouse forward looks down.");
    }
    ImGui::EndChild();

    Gap(8);
    ImGui::SetCursorPosX(x0);
    if (ImGui::Button("Set to defaults")) {
        std::vector<std::pair<const char *, int>> all;
        for (ModSetting &m : g_mods) {
            m.value = m.def;
            all.push_back({ m.key, m.def });
        }
        WriteMods(all);
    }
    ImGui::SameLine();
    ImGui::PushFont(Small);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(Dim, "Brightness keeps its setting.");
    ImGui::PopFont();

    BackButton();
}

static void AboutItem(const char *name, const char *text)
{
    using namespace Theme;
    ImGui::TextColored(Text, "%s", name);
    ImGui::Indent(18.f * Scale);
    ImGui::TextColored(Dim, "%s", text);
    ImGui::Unindent(18.f * Scale);
    ImGui::Dummy(ImVec2(0.f, 4.f * Scale));
}

static void AboutSection(const char *title)
{
    using namespace Theme;
    ImGui::Dummy(ImVec2(0.f, 10.f * Scale));
    ImGui::TextColored(Impact, "%s", title);
    ImGui::Separator();
}

static void DrawAbout()
{
    using namespace Theme;
    CentredText("About Recompilation", Impact);
    CentredText(std::string("v") + kVersion, Dim, Small);
    Gap(10);

    float w = fminf(760.f * Scale, ImGui::GetWindowWidth() - 60.f * Scale);
    ImGui::SetCursorPosX((ImGui::GetWindowWidth() - w) * 0.5f);
    float h = ImGui::GetContentRegionAvail().y - 90.f * Scale;
    if (ImGui::BeginChild("##about", ImVec2(w, h))) {
        ImGui::PushTextWrapPos(w - 24.f * Scale);

        // First, not last: a warning nobody scrolls to is a warning nobody reads.
        AboutSection("Work in progress");
        ImGui::TextColored(Warn, "This is an early recompilation and it has not been played through. "
                                 "Expect problems, including ones that can block progress. Save often, "
                                 "and keep more than one save.");

        AboutSection("Recompilation");
        AboutItem("xboxrecomp", "by sp00nznet -- the Xbox static recompiler and runtime this is built on "
                                "(MIT). This project uses a fork of it. Not affiliated with or endorsed "
                                "by them.");
        AboutItem("xemu", "the open-source Xbox emulator (GPL-2.0-or-later). The runtime's graphics and "
                          "audio hardware code is derived from it, and it is the reference this port is "
                          "checked against.");

        AboutSection("Original game");
        AboutItem("Breakdown", "developed and published by Namco (2004). All game code, assets and "
                               "trademarks belong to their respective owners. This launcher distributes "
                               "none of them -- it rebuilds the game from the disc you already own, on "
                               "your own computer.");

        AboutSection("Libraries and tools");
        AboutItem("Dear ImGui", "by Omar Cornut and contributors (MIT) -- this launcher's interface");
        AboutItem("Liberation fonts", "by Red Hat (SIL Open Font License 1.1) -- the lettering of the game's "
                                      "Mods page on the title screen");
        AboutItem("stb_truetype", "by Sean Barrett (public domain) -- draws that lettering");
        AboutItem("Capstone", "disassembly framework (BSD) -- reads the game's code during the build");
        AboutItem("Python", "by the Python Software Foundation (PSF License) -- runs the build");
        AboutItem("Zig", "by the Zig Software Foundation (MIT) -- the C compiler for the build");
        AboutItem("CMake and Ninja", "by Kitware (BSD-3-Clause) and the Ninja authors (Apache-2.0)");

        Gap(8);
        ImGui::TextColored(Dim, "Licenses differ between components. See each project's own license for "
                                "the terms that apply to it.");
        ImGui::PopTextWrapPos();
    }
    ImGui::EndChild();

    BackButton();
}

static void DrawSplash(HWND hwnd)
{
    using namespace Theme;
    if (BeginPage("##splash")) {
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        ImDrawList *dl = ImGui::GetWindowDrawList();
        g_honeycomb.Draw(dl, vp->WorkPos, vp->WorkSize);
        float h = ImGui::GetWindowHeight();

        if (g_page != SplashPage::Main) {
            // A dark plate over the whole honeycomb: these pages are for reading.
            dl->AddRectFilled(vp->WorkPos, ImVec2(vp->WorkPos.x + vp->WorkSize.x,
                                                  vp->WorkPos.y + vp->WorkSize.y), Col(Bg, 0.90f));
            ImGui::SetCursorPosY(40.f * Scale);
            // While a folder dialog from Options is open, the page waits for it
            // (a pad still reaches the menu through XInput).
            bool picking = PickingFolder();
            if (picking) ImGui::BeginDisabled();
            if (g_page == SplashPage::Options) DrawOptions(hwnd);
            else if (g_page == SplashPage::Mods) DrawMods();
            else DrawAbout();
            if (picking) ImGui::EndDisabled();
            // B on the pad, or Escape, goes back -- unless a slider or text
            // field is being edited, where the same key means "stop editing".
            if (!picking && !ImGui::IsAnyItemActive() &&
                (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))) {
                g_page = SplashPage::Main;
                g_focusPlay = true;
            }
            ImGui::End();
            return;
        }

        ImGui::SetCursorPosY(h * 0.14f);
        // A dark plate behind the title so the honeycomb never fights the text.
        ImVec2 p = ImGui::GetCursorScreenPos();
        dl->AddRectFilled(ImVec2(vp->WorkPos.x, p.y - 16.f * Scale),
                          ImVec2(vp->WorkPos.x + vp->WorkSize.x, p.y + 170.f * Scale), Col(Bg, 0.82f));
        Logo(Impact);
        Gap(30);

        // Sized and spaced as in the PS1 recomp launchers, but shorter when
        // five of them would run into the lines at the bottom (a small
        // screen, whose window is less than 720 high).
        const float bw = 320.f, gap = 8.f;
        float bh = 58.f, spacing = ImGui::GetStyle().ItemSpacing.y;
        float room = (h - 80.f * Scale) - ImGui::GetCursorPosY() - 4.f * (gap * Scale + 2.f * spacing);
        if (room < 5.f * bh * Scale) bh = fmaxf(36.f, room / (5.f * Scale));
        ImGui::PushFont(Ui);
        if (g_gameRun) {
            if (CentredButton("Play Game", bw, bh)) g_playRequested = true;
        } else {
            ImGui::PushFont(Small);
            CentredText(g_gameError, Error);
            ImGui::PopFont();
            Gap(10);
            // The failed DLL may still be loaded, and Windows will not let the
            // build replace a loaded DLL: rebuild from a fresh process instead.
            if (CentredButton("Rebuild the game", bw, bh)) {
                DeleteFileW(g_paths.ready.c_str());
                DeleteFileW(Join(g_paths.work, L"stamps\\build.json").c_str());
                g_screen = Screen::Restarting;
            }
        }
        // Something is selected on arrival, so a pad user need not press a
        // direction first to find out the menu is there.
        if (g_focusPlay) { ImGui::SetItemDefaultFocus(); ImGui::SetKeyboardFocusHere(-1); g_focusPlay = false; }
        Gap(gap);
        if (CentredButton("Options", bw, bh)) g_page = SplashPage::Options;
        Gap(gap);
        if (CentredButton("Mods", bw, bh)) {
            LoadMods();
            g_page = SplashPage::Mods;
        }
        Gap(gap);
        if (CentredButton("About", bw, bh)) g_page = SplashPage::About;
        Gap(gap);
        if (CentredButton("Exit", bw, bh)) PostQuitMessage(0);
        ImGui::PopFont();

        ImGui::SetCursorPosY(h - 70.f * Scale);
        CentredText(std::string("Known issue in ") + kVersion +
                        ": in some rooms the background music plays a short repeating fragment.",
                    Warn, Small);
        CentredText(std::string("v") + kVersion + "  -  rebuilt from your own disc; no game data is included.",
                    Dim, Small);
    }
    ImGui::End();
}

// ── Window and Direct3D ─────────────────────────────────────────

static ID3D11Device *g_device;
static ID3D11DeviceContext *g_context;
static IDXGISwapChain *g_swap;
static ID3D11RenderTargetView *g_rtv;
static bool g_menuLive;   // the menu owns the window's swap chain
static bool g_gameLive;   // the game DLL owns the window

static void CreateRtv()
{
    ID3D11Texture2D *back = nullptr;
    if (SUCCEEDED(g_swap->GetBuffer(0, IID_PPV_ARGS(&back)))) {
        g_device->CreateRenderTargetView(back, nullptr, &g_rtv);
        back->Release();
    }
}

static bool CreateDevice(HWND hwnd)
{
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2,
                                               D3D11_SDK_VERSION, &sd, &g_swap, &g_device, &got, &g_context);
    if (hr == DXGI_ERROR_UNSUPPORTED)
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2,
                                           D3D11_SDK_VERSION, &sd, &g_swap, &g_device, &got, &g_context);
    if (FAILED(hr)) { Log("D3D11 device creation failed: 0x%08lX", (unsigned long)hr); return false; }
    // Alt+Enter is ours (borderless full screen); DXGI's own would switch the
    // display mode.
    IDXGIFactory *factory = nullptr;
    if (SUCCEEDED(g_swap->GetParent(__uuidof(IDXGIFactory), (void **)&factory))) {
        factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
        factory->Release();
    }
    CreateRtv();
    return true;
}

// Two windows. The frame is the top-level window the user sees, moves and
// makes full screen; it is black. The view is a child of it, kept at the
// game's 4:3 and centred, and is what the menu and then the game draw into.
// The game's swap chain is a fixed 640x480 that DXGI stretches over its
// window, so drawing into the frame itself would squash the picture on any
// screen that is not 4:3; the bars come from the frame showing round it.
// The Widescreen mod makes the game's swap chain 16:9 instead, and the view
// takes that shape from Play on; the menu before it is always 4:3.
static WINDOWPLACEMENT g_windowed = { sizeof(WINDOWPLACEMENT) };
static bool g_wideView;

static void LayoutView()
{
    RECT c;
    GetClientRect(g_frame, &c);
    int fw = c.right, fh = c.bottom;
    if (!g_view || fw <= 0 || fh <= 0) return;
    int across = g_wideView ? 16 : 4, down = g_wideView ? 9 : 3;
    int w = fw, h = fw * down / across;
    if (h > fh) { h = fh; w = fh * across / down; }
    SetWindowPos(g_view, nullptr, (fw - w) / 2, (fh - h) / 2, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

// Widescreen at Play: widen a window that is neither full screen nor
// maximised to 16:9 at the same height, so the picture has no bars. It grows
// about its centre and stays on its monitor's work area.
static void FitWindowToGame()
{
    if (!g_wideView || g_fullscreen || IsZoomed(g_frame)) return;
    RECT wr, cr;
    GetWindowRect(g_frame, &wr);
    GetClientRect(g_frame, &cr);
    int edgeW = (wr.right - wr.left) - cr.right, edgeH = (wr.bottom - wr.top) - cr.bottom;
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoW(MonitorFromWindow(g_frame, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT &work = mi.rcWork;
    int ch = cr.bottom, cw = ch * 16 / 9, most = (work.right - work.left) - edgeW;
    if (cw > most) { cw = most; ch = cw * 9 / 16; }
    int w = cw + edgeW, h = ch + edgeH;
    int left = wr.left - (w - (wr.right - wr.left)) / 2;
    if (left + w > work.right) left = work.right - w;
    if (left < work.left) left = work.left;
    SetWindowPos(g_frame, nullptr, left, wr.top, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

// Borderless full screen on whichever monitor the window is on: no display
// mode change, so switching is instant and other windows stay where they are.
static void SetFullscreen(bool on)
{
    LONG_PTR style = GetWindowLongPtrW(g_frame, GWL_STYLE);
    bool is = !(style & WS_OVERLAPPEDWINDOW);
    if (on == is) return;
    if (on) {
        MONITORINFO mi = { sizeof mi };
        GetWindowPlacement(g_frame, &g_windowed);
        GetMonitorInfoW(MonitorFromWindow(g_frame, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowLongPtrW(g_frame, GWL_STYLE, (style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
        SetWindowPos(g_frame, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        SetWindowLongPtrW(g_frame, GWL_STYLE, (style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(g_frame, &g_windowed);
        SetWindowPos(g_frame, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                                                  SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    LayoutView();
    SetFocus(g_view);
}

static LRESULT CALLBACK FrameProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_SIZE:
        LayoutView();
        return 0;
    case WM_SETFOCUS:
        if (g_view) SetFocus(g_view);   // keys go to the view, menu and game alike
        return 0;
    case WM_ERASEBKGND: {
        RECT c;
        GetClientRect(hwnd, &c);
        FillRect((HDC)wp, &c, (HBRUSH)GetStockObject(BLACK_BRUSH));
        return 1;
    }
    case WM_DPICHANGED: {
        const RECT *r = (const RECT *)lp;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((wp & 0xfff0) == SC_KEYMENU) return 0;   // Alt alone must not open a menu
        break;
    case WM_CLOSE:
        // While the game runs, its own handler on the view flushes its logs
        // and ends the process.
        if (g_view) SendMessageW(g_view, WM_CLOSE, 0, 0);
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Hand the window to the game: everything the menu drew with goes, so the
// game's own device can create its swap chain on the same window.
static void ReleaseMenu()
{
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    g_menuLive = false;
    if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
    if (g_context) { g_context->ClearState(); g_context->Flush(); }
    if (g_swap) { g_swap->Release(); g_swap = nullptr; }
    if (g_context) { g_context->Release(); g_context = nullptr; }
    if (g_device) { g_device->Release(); g_device = nullptr; }
}

// The view's procedure. In the game the game's own procedure sits in front
// of this one and passes on what it does not handle, so F11 and Alt+Enter
// work there too.
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    bool altEnter = msg == WM_SYSKEYDOWN && wp == VK_RETURN && (lp & (1 << 29));
    if ((msg == WM_KEYDOWN && wp == VK_F11) || altEnter) {
        if (!(lp & (1 << 30))) {   // not a key repeat
            g_fullscreen = !g_fullscreen;
            SetFullscreen(g_fullscreen);
            SaveSettings();
        }
        return 0;
    }
    if (msg == WM_SYSCHAR && wp == '\r') return 0;   // no beep for Alt+Enter
    if (g_menuLive && ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return 1;
    switch (msg) {
    case WM_SIZE:
        if (g_menuLive && g_swap && wp != SIZE_MINIMIZED) {
            if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
            g_swap->ResizeBuffers(0, LOWORD(lp), HIWORD(lp), DXGI_FORMAT_UNKNOWN, 0);
            CreateRtv();
        }
        return 0;
    case WM_SYSCOMMAND:
        if ((wp & 0xfff0) == SC_KEYMENU) return 0;   // Alt alone must not open a menu
        break;
    case WM_MOUSEACTIVATE:
        SetFocus(hwnd);
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI GameThread(LPVOID hwnd)
{
    Log("game started");
    g_gameRun((HWND)hwnd);   // never returns; closing the window ends the process
    return 0;
}

static void Restart()
{
    // The fresh process prepares the game before it touches Direct3D (see the
    // top of this file).
    wchar_t exe[MAX_PATH * 4];
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 4);
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\"";
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    } else {
        Log("restart failed: %lu", GetLastError());
    }
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int)
{
    // Per-monitor DPI awareness, looked up so the exe still starts on systems
    // without it.
    typedef BOOL(WINAPI * SetCtxFn)(HANDLE);
    if (auto set = (SetCtxFn)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"),
                                                    "SetProcessDpiAwarenessContext"))
        set((HANDLE)-4 /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */);

    InitPaths();
    g_log = _wfopen(Join(g_paths.logs, L"launcher.log").c_str(), L"ab");
    Log("Breakdown launcher %s; tools %s; data %s", kVersion, Utf8(g_paths.tools).c_str(),
        Utf8(g_paths.data).c_str());
    LoadSettings();
    LoadMods();
    PruneLogs();
    Log("recompiled game folder: %s%s", Utf8(WorkDir()).c_str(), g_workAsked ? "" : " (not asked yet)");

    // A move chosen in Options, copied now, before anything loads the game
    // DLL from either folder. Dropped if there is nothing left to copy.
    if (!g_copyFrom.empty() && (!DirExists(g_copyFrom) || SamePath(g_copyFrom, WorkDir()))) {
        Log("nothing to copy from %s", Utf8(g_copyFrom).c_str());
        g_copyFrom.clear();
        SaveSettings();
    }

    // Order matters: prepare the game, if it is built, before any Direct3D.
    // A finished build plays without the disc image; the image is only needed
    // to build.
    bool haveIso = !g_isoPath.empty() && ValidateIso(g_isoPath).empty();
    bool build = false;
    if (!g_copyFrom.empty()) {
        g_copy = new CopyJob();
        g_screen = Screen::Copy;
    } else if (BuildIsReady()) {
        if (PrepareGame()) Log("game prepared; log %s", Utf8(g_gameLog).c_str());
        else Log("prepare failed: %s", g_gameError.c_str());
        g_screen = Screen::Splash;
    } else if (haveIso) {
        build = true;   // asks where first if it has to (BuildOrAskWhere), once the window is up
        g_screen = Screen::Build;
    } else {
        g_isoPath.clear();
        g_screen = Screen::Iso;
    }

    WNDCLASSEXW fc = { sizeof fc };
    fc.lpfnWndProc = FrameProc;
    fc.hInstance = inst;
    fc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    fc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    fc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    fc.lpszClassName = L"BreakdownFrame";
    RegisterClassExW(&fc);

    WNDCLASSEXW wc = { sizeof wc };
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"BreakdownLauncher";
    RegisterClassExW(&wc);

    // 4:3, the game's own shape, so there are no bars in a window. Sized to
    // the primary monitor's DPI and kept within its work area.
    HDC screen = GetDC(nullptr);
    float scale = GetDeviceCaps(screen, LOGPIXELSX) / 96.f;
    ReleaseDC(nullptr, screen);
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int ch = (int)(720 * scale), cw = ch * 4 / 3;
    int maxH = (work.bottom - work.top) * 9 / 10;
    if (ch > maxH) { ch = maxH; cw = ch * 4 / 3; }
    RECT r = { 0, 0, cw, ch };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    g_frame = CreateWindowExW(0, fc.lpszClassName, L"Breakdown", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                              CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr,
                              nullptr, inst, nullptr);
    HWND hwnd = g_frame ? CreateWindowExW(0, wc.lpszClassName, L"Breakdown", WS_CHILD | WS_VISIBLE, 0, 0,
                                          cw, ch, g_frame, nullptr, inst, nullptr)
                        : nullptr;
    g_view = hwnd;
    LayoutView();
    if (!hwnd || !CreateDevice(hwnd)) {
        MessageBoxW(nullptr, L"Breakdown could not open its window (Direct3D 11 is required).",
                    L"Breakdown", MB_ICONERROR);
        return 1;
    }
    ShowWindow(g_frame, SW_SHOWDEFAULT);
    if (g_fullscreen) SetFullscreen(true);
    UpdateWindow(g_frame);
    SetFocus(g_view);

    typedef UINT(WINAPI * DpiForWindowFn)(HWND);
    if (auto dpiFor = (DpiForWindowFn)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"))
        scale = dpiFor(g_frame) / 96.f;
    Theme::Scale = scale;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;   // nothing to remember between runs
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    Theme::LoadFonts(scale);
    ImGui::GetStyle().ScaleAllSizes(scale);
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_device, g_context);
    g_menuLive = true;

    if (build) BuildOrAskWhere();
    if (g_screen == Screen::Copy) g_copy->Start(g_copyFrom, WorkDir());
    // Testing aid: BREAKDOWN_AUTOPLAY=1 presses Play as soon as the splash is up.
    if (g_screen == Screen::Splash && g_gameRun && Env(L"BREAKDOWN_AUTOPLAY") == L"1")
        g_playRequested = true;

    MSG msg;
    for (;;) {
        if (g_gameLive) {
            // The game draws on its own threads; this thread only delivers the
            // window's messages (the game's handler sits in front of ours).
            BOOL got = GetMessageW(&msg, nullptr, 0, 0);
            if (got <= 0) break;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }
        bool quit = false;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) quit = true;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (quit) break;
        if (IsIconic(hwnd)) { Sleep(50); continue; }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        Theme::Push();
        ImGui::PushFont(Theme::Body);
        switch (g_screen) {
        case Screen::Iso: DrawIso(hwnd); break;
        case Screen::Location: DrawLocation(); break;
        case Screen::Build: DrawBuild(); break;
        case Screen::Copy: DrawCopy(); break;
        case Screen::Splash: DrawSplash(hwnd); break;
        case Screen::Restarting:
            if (Theme::BeginPage("##restart")) {
                ImGui::SetCursorPosY(ImGui::GetWindowHeight() * 0.45f);
                Theme::CentredText("Starting Breakdown...", Theme::Text);
            }
            ImGui::End();
            break;
        }
        ImGui::PopFont();
        Theme::Pop();
        ImGui::Render();

        const float bg[4] = { Theme::Bg.x, Theme::Bg.y, Theme::Bg.z, 1.f };
        g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_context->ClearRenderTargetView(g_rtv, bg);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_swap->Present(1, 0);

        if (g_screen == Screen::Restarting) {
            Log("restarting");
            Restart();
            break;
        }
        if (g_playRequested) {
            g_playRequested = false;
            ApplyOptions();
            ReleaseMenu();
            // Before the game's swap chain exists: it takes the view's size.
            g_wideView = g_mods[ModWidescreen].value != 0;
            {
                std::string line;
                for (const ModSetting &m : g_mods)
                    line += std::string(line.empty() ? "" : " ") + m.key + "=" + std::to_string(m.value);
                Log("mods: %s", line.c_str());
            }
            FitWindowToGame();
            LayoutView();
            g_gameLive = true;
            HANDLE t = CreateThread(nullptr, 16u << 20, GameThread, hwnd, STACK_SIZE_PARAM_IS_A_RESERVATION,
                                    nullptr);
            if (t) CloseHandle(t);
            else { Log("could not start the game thread: %lu", GetLastError()); break; }
        }
    }

    if (g_menuLive) ReleaseMenu();
    if (IsWindow(g_frame)) DestroyWindow(g_frame);
    Log("launcher exiting");
    // The game, once prepared, has threads of its own; end them with us.
    ExitProcess(0);
}
