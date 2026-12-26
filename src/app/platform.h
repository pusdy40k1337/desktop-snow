// Windows platform helpers: clocks, monitors, DPI, paths, power, autostart, logging.
#pragma once
#include "../core/updates.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../core/world.h"

namespace snow::win {

// Custom messages posted to the control window.
constexpr UINT WM_APP_SCENE_MASK = WM_APP + 7;
constexpr UINT WM_APP_TRAY = WM_APP + 1;
constexpr UINT WM_APP_FOREGROUND = WM_APP + 2;
constexpr UINT WM_APP_DECOR_UPDATE = WM_APP + 3;
constexpr UINT WM_APP_ENGINE_STARTED = WM_APP + 4;
constexpr UINT WM_APP_FS_CHECK = WM_APP + 5;  // re-evaluate fullscreen (foreground moved/resized)

double Now();                      // QPC seconds
double QpcToSeconds(int64_t qpc);  // absolute QPC ticks -> seconds (same clock as Now)
int64_t SecondsToQpc(double s);

std::wstring Widen(const std::string& utf8);
std::string Narrow(const std::wstring& w);
std::string ToLowerAscii(std::string s);

struct MonitorHandle {
  HMONITOR handle;
  MonitorInfo info;
};
std::vector<MonitorHandle> EnumerateMonitors();
// Shell records autohide ownership; otherwise a panel parked offscreen can
// appear to belong to an adjacent physical monitor. Query only on topology
// / work-area changes, not across the renderer's frame loop.
std::vector<HWND> AutoHideBars(RectI monitor);
float MonitorScale(HMONITOR mon);
float ScaleAtPoint(int x, int y);

DWORD OsBuild();
bool IsWindows11();
uint16_t UiLanguagePrimaryId();

std::wstring ExePath();
std::wstring ExeDir();
// How the app was delivered: the archive with the marker file is portable and
// keeps settings and logs beside the exe; a lone exe keeps them in
// %LOCALAPPDATA%\DesktopSnow and leaves its own folder untouched.
AppMode LaunchMode();
std::wstring AppDataDir();          // data folder for the current mode (created)
std::wstring PreviousRoamingDir();  // the pre-portable %APPDATA%\DesktopSnow
std::wstring LogDir();              // <data>\logs (created)
std::wstring LegacySettingsPath();  // the Electron app's settings.json

// Visible frame bounds (no invisible resize borders). Falls back to GetWindowRect.
bool GetFrameBounds(HWND hwnd, RECT& out);
std::optional<RectI> ReadExtendedFrame(HWND hwnd);
// Physical left button as seen by the low-level hook (GetAsyncKeyState stays 0
// when the hook swallows a click).
bool HookLeftButtonDown();
void SetHookLeftButton(bool down);
// The window currently inside a user move/resize loop (GUI_INMOVESIZE + LMB),
// or nullptr. Works even for Explorer's custom frame.
HWND WindowInMoveSize();
bool IsCloaked(HWND hwnd);
std::string ProcessName(DWORD pid);  // lower-case exe file name, cached
std::string WindowTitle(HWND hwnd);
std::string WindowClass(HWND hwnd);
// Desktop, shell popups and input/IME windows that never hold snow and never
// count as an app (Alt+Tab, Start, menus, tooltips...). Taskbars are not included.
bool IsShellPopupClass(const std::string& cls);

struct PowerState {
  bool onBattery = false;
  bool saver = false;
};
PowerState QueryPower();
bool SystemAnimationsEnabled();

bool AutostartEnabled();
bool SetAutostart(bool enable);
void RefreshStartupPath();

void LogInit(const std::wstring& instance, bool console, const std::wstring& file = {});
void Log(const char* fmt, ...);

// Parses "Ctrl+Alt+S" style strings for RegisterHotKey.
bool ParseHotkey(const std::string& text, UINT& mods, UINT& vk);

}  // namespace snow::win
