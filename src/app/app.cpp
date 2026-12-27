#include "../core/frost.h"
#include "app.h"

#ifndef SNOW_BUILD_ID
#define SNOW_BUILD_ID "dev"
#endif

#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>
#include <wtsapi32.h>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <fstream>

#include "../core/theme.h"
#include "../core/ui_strings.h"

namespace snow::win {

namespace {

enum : UINT {
  ID_ENABLED = 100,
  ID_SETTINGS, ID_STARTUP, ID_AUTO_UPDATE, ID_CHECK_UPDATE,
  ID_PAUSE_HOUR,
  ID_SUMMON_SNOWPLOW,
  ID_QUIT,
};

enum : UINT_PTR { T_FULLSCREEN = 1, T_SAVE, T_MONITORS, T_SLOW, T_TOPMOST, T_QUIT_AFTER, T_FS_DEBOUNCE, T_PAUSE_HOUR, T_TRAIN_NOW, T_FAST_FS, T_UPDATE_AUTO, T_UPDATE_POLL, T_FROST_NOW };
constexpr UINT HK_TOGGLE = 1, HK_DECORATE = 2;
constexpr UINT WM_APP_SECOND_INSTANCE = WM_APP + 10;
constexpr size_t kDiagHistory = 200;  // decision changes kept for "Copy diagnostics"

App* g_app = nullptr;

// GUID_POWER_SAVING_STATUS / GUID_ACDC_POWER_SOURCE / GUID_CONSOLE_DISPLAY_STATE
const GUID kPowerSaving = {0xe00958c0, 0xc213, 0x4ace, {0xac, 0x77, 0xfe, 0xcc, 0xed, 0x2e, 0xee, 0xa5}};
const GUID kAcDc = {0x5d3e9a59, 0xe9d5, 0x4b00, {0xa6, 0xbd, 0xff, 0x34, 0xff, 0x51, 0x65, 0x48}};
const GUID kDisplayState = {0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};

std::wstring W(const char* s) { return Widen(s); }
std::wstring W(UiStr s, Lang l) { return Widen(UiTr(s, l)); }

std::string Fmt(const char* fmt, ...) {
  char buf[2048];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  return buf;
}

std::string RectText(const RectI& r) { return Fmt("%d,%d,%d,%d", r.left, r.top, r.right, r.bottom); }

std::string LocalTimeText(bool withDate) {
  SYSTEMTIME st;
  GetLocalTime(&st);
  if (withDate)
    return Fmt("%04u-%02u-%02u %02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
  return Fmt("%02u:%02u:%02u.%03u", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
}

}  // namespace

const char* App::T(Str s) const { return Tr(s, lang_); }

// ------------------------------------------------------------------- state

void App::LoadState() {
  std::wstring dir = AppDataDir();
  std::wstring name = opts_.instance == L"main" ? std::wstring(L"state.json") : opts_.instance + L".json";
  std::wstring file = dir + L"\\" + name;
  // One-time move of the pre-portable roaming state (written by older builds)
  // into the mode's own folder, so an update never loses the settings.
  if (LaunchMode() != AppMode::Portable && !std::filesystem::exists(file)) {
    const std::wstring roaming = PreviousRoamingDir();
    if (!roaming.empty()) {
      std::error_code ec;
      const auto previous = std::filesystem::path(roaming + L"\\" + name);
      if (std::filesystem::exists(previous, ec))
        std::filesystem::copy_file(previous, file, std::filesystem::copy_options::skip_existing, ec);
      if (!ec) Log("state: moved the roaming settings into %%LOCALAPPDATA%%");
    }
  }
  store_ = std::make_unique<StateStore>(std::filesystem::path(file));
  LoadResult r = store_->load(state_, std::filesystem::path(LegacySettingsPath()));
  Log("state: file=%d backup=%d quarantined=%d legacy=%d newer=%d %s", r.fromFile, r.fromBackup,
      r.corruptFileQuarantined, r.migratedLegacy, r.newerVersion, r.message.c_str());
  if (r.corruptFileQuarantined) Balloon(T(Str::TipStateRecovered));
  if (opts_.interactive) RefreshStartupPath();
  state_.settings.launchAtStartup = AutostartEnabled();
  // The debug layer is opt-in only: a persisted debugOverlay flag is ignored
  // unless this run was started with --debug (TEST.cmd/harness pass it).
  if (opts_.debug) state_.settings.debugOverlay = true;
  else state_.settings.debugOverlay = false;
}

void App::ScheduleSave() {
  if (opts_.noPersist) return;
  SetTimer(hwnd_, T_SAVE, 600, nullptr);
}

void App::SaveNow() {
  KillTimer(hwnd_, T_SAVE);
  if (opts_.noPersist || !store_) return;
  std::string err;
  if (!store_->save(state_, &err)) Log("state: save failed: %s", err.c_str());
}

void App::RefreshSystemState() {
  PowerState p = QueryPower();
  onBattery_ = p.onBattery;
  battery_ = state_.settings.batterySaver && (p.onBattery || p.saver);
  remote_ = GetSystemMetrics(SM_REMOTESESSION) != 0;
  const std::string& rm = state_.settings.reducedMotion;
  reduced_ = rm == "on" || (rm == "auto" && !SystemAnimationsEnabled());
  time_t t = time(nullptr);
  tm lt{};
  localtime_s(&lt, &t);
  night_ = NightFactor(lt.tm_hour, lt.tm_min);
  lang_ = ResolveLanguage(state_.settings.language, UiLanguagePrimaryId());
}

void App::PushConfig() {
  EngineConfig cfg;
  cfg.settings = state_.settings;
  cfg.paused = !state_.settings.enabled || systemPaused_ || displayOff_ || pauseUntil_ > 0 ||
               (state_.settings.pauseOnBattery && onBattery_);
  cfg.batteryMode = battery_;
  cfg.remoteSession = remote_;
  cfg.reducedMotion = reduced_;
  cfg.night = night_;
  cfg.hiddenMonitors = hiddenMonitors_;
  for (const auto& id : state_.settings.disabledMonitors)
    if (std::find(cfg.hiddenMonitors.begin(), cfg.hiddenMonitors.end(), id) == cfg.hiddenMonitors.end())
      cfg.hiddenMonitors.push_back(id);
  cfg.decorateMode = decorate_;
  cfg.activeTool = tool_;
  cfg.hoverId = hoverId_;
  cfg.selection = decorSelection_;
  cfg.paletteLeft = state_.settings.paletteLeft;
  cfg.paletteTop = state_.settings.paletteTop;
  cfg.pickerOpen = colorPopup_.open;
  cfg.pickerX = colorPopup_.at.x;
  cfg.pickerY = colorPopup_.at.y;
  cfg.pickerSelected = colorPopup_.selected;
  cfg.lang = lang_;
  for (const auto& d : diag_) {
    cfg.diagText += Fmt("%s: %s - %s%s%s\n", d.id.c_str(), d.decision.pause ? "PAUSED" : "snowing",
                        PauseReasonName(d.decision.reason), d.exe.empty() ? "" : ", ", d.exe.c_str());
    cfg.diagText += Fmt("  rule: %s\n", d.decision.rule);
  }
  if (!diagShell_.empty()) cfg.diagText += "shell: " + diagShell_ + "\n";
  if (opts_.harness) {
    cfg.paused = false;
    cfg.hiddenMonitors.clear();
  }
  engine_.SetConfig(cfg);
  // Update the editor's native desktop holes; never raise it again in
  // response to a foreground or configuration change.
  if(decorate_)UpdateCatcherRegions();
}

void App::PushDecor() { engine_.SetDecor(state_.decor); }

namespace {

ShellNotifyState QueryShellState(std::string& text) {
  QUERY_USER_NOTIFICATION_STATE q{};
  if (FAILED(SHQueryUserNotificationState(&q))) {
    text = "query failed";
    return ShellNotifyState::Unknown;
  }
  static const char* kNames[] = {"?",
                                 "QUNS_NOT_PRESENT",
                                 "QUNS_BUSY",
                                 "QUNS_RUNNING_D3D_FULL_SCREEN",
                                 "QUNS_PRESENTATION_MODE",
                                 "QUNS_ACCEPTS_NOTIFICATIONS",
                                 "QUNS_QUIET_TIME",
                                 "QUNS_APP"};
  int v = static_cast<int>(q);
  text = Fmt("%s(%d)", v >= 1 && v <= 7 ? kNames[v] : "?", v);
  switch (q) {
    case QUNS_BUSY: return ShellNotifyState::Busy;
    case QUNS_RUNNING_D3D_FULL_SCREEN: return ShellNotifyState::D3DFullscreen;
    case QUNS_PRESENTATION_MODE: return ShellNotifyState::Presentation;
    default: return ShellNotifyState::Normal;
  }
}

std::string DescribeWindow(HWND h, const RECT* frame = nullptr) {
  if (!h) return "none";
  DWORD pid = 0;
  GetWindowThreadProcessId(h, &pid);
  RECT r{};
  if (frame) r = *frame;
  else GetFrameBounds(h, r);
  LONG style = GetWindowLongW(h, GWL_STYLE), ex = GetWindowLongW(h, GWL_EXSTYLE);
  return Fmt("0x%08llX class=\"%s\" exe=%s frame=%s zoomed=%d caption=%d topmost=%d floating=%d",
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(h)), WindowClass(h).c_str(),
             ProcessName(pid).c_str(), RectText(RectI(r.left, r.top, r.right, r.bottom)).c_str(), IsZoomed(h) ? 1 : 0,
             (style & WS_CAPTION) == WS_CAPTION ? 1 : 0, (ex & WS_EX_TOPMOST) ? 1 : 0,
             ((ex & WS_EX_TOOLWINDOW) || GetWindow(h, GW_OWNER)) ? 1 : 0);
}

// Top-level windows that could be a fullscreen app or a maximised window, in
// z-order (topmost first); hwnds gets the matching handles. Skip our process.
std::vector<FsWindow> FullscreenCandidates(std::vector<HWND>& hwnds) {
  struct Ctx {
    std::vector<FsWindow> out;
    std::vector<HWND>* hwnds;
    HWND fgRoot;
    DWORD fgPid;
    DWORD ownPid;
  } ctx{{}, &hwnds, nullptr, 0, GetCurrentProcessId()};
  hwnds.clear();
  HWND fg = GetForegroundWindow();
  ctx.fgRoot = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
  if (fg) GetWindowThreadProcessId(fg, &ctx.fgPid);
  EnumWindows(
      [](HWND h, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        FsWindow w;
        w.visible = IsWindowVisible(h) != FALSE;
        w.minimized = IsIconic(h) != FALSE;
        if (!w.visible || w.minimized) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        w.cloaked = IsCloaked(h);
        if (pid == c->ownPid || w.cloaked) return TRUE;
        LONG style = GetWindowLongW(h, GWL_STYLE), ex = GetWindowLongW(h, GWL_EXSTYLE);
        if (style & WS_CHILD) return TRUE;
        w.foreground = h == c->fgRoot;
        w.foregroundProcess = pid != 0 && pid == c->fgPid;
        w.layered = (ex & WS_EX_LAYERED) != 0;
        w.clickThrough = (ex & WS_EX_TRANSPARENT) != 0;
        if (w.layered) {
          BYTE alpha = 255;
          DWORD flags = 0;
          if (GetLayeredWindowAttributes(h, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0) return TRUE;
        }
        std::string cls = WindowClass(h);
        w.captioned = (style & WS_CAPTION) == WS_CAPTION;
        w.borderlessTool = (ex & WS_EX_TOOLWINDOW) != 0 && !w.captioned;
        // Resolve process names for the foreground or borderless windows,
        // including a possible capture overlay still present behind the editor.
        w.screenCapture = (w.foreground || !w.captioned) && IsScreenCaptureWindow(ProcessName(pid), w.captioned);
        if (!w.screenCapture &&
            (cls == "Shell_TrayWnd" || cls == "Shell_SecondaryTrayWnd" || IsShellPopupClass(cls))) return TRUE;
        RECT r;
        // Borderless layered viewers draw to their window bounds; a DWM
        // visible-frame inset can hide the strip that covers the taskbar.
        if (w.layered && !w.captioned) {
          if (!GetWindowRect(h, &r)) return TRUE;
        } else if (!GetFrameBounds(h, r)) {
          return TRUE;
        }
        w.frame = RectI(r.left, r.top, r.right, r.bottom);
        w.topmost = (ex & WS_EX_TOPMOST) != 0;
        WINDOWPLACEMENT wp{};
        wp.length = sizeof(wp);
        const bool placedMax = GetWindowPlacement(h, &wp) && PlacementSaysMaximized(wp.showCmd, wp.flags);
        // Pause from the first frame of the restore animation, not after it.
        w.zoomed = IsZoomed(h) != FALSE || placedMax;
        w.floating = (ex & WS_EX_TOOLWINDOW) != 0 || GetWindow(h, GW_OWNER) != nullptr;
        if (!CanAffectFullscreenPause(w)) return TRUE;
        c->out.push_back(w);
        c->hwnds->push_back(h);
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&ctx));
  return std::move(ctx.out);
}

}  // namespace

void App::CheckFullscreen(bool immediate) {
  if (opts_.harness) return;
  // Always decided (cheap) so diagnostics and the settings window can explain
  // the state even when both pauses are switched off.
  std::vector<MonitorHandle> mons = EnumerateMonitors();
  std::vector<FsMonitor> fm;
  for (const auto& m : mons) fm.push_back(FsMonitor{m.info.rect, m.info.work});
  ShellNotifyState shell = QueryShellState(diagShell_);
  std::vector<HWND> hwnds;
  std::vector<FsWindow> wins = FullscreenCandidates(hwnds);
  PauseOptions po;
  po.fullscreen = state_.settings.pauseFullscreen;
  po.maximized = state_.settings.pauseMaximized;
  std::vector<PauseDecision> dec = DecidePause(fm, wins, shell, po);

  std::vector<std::string> raw;
  bool capturePause = false;
  std::vector<MonitorDiag> diag;
  std::string key;
  for (size_t i = 0; i < mons.size(); ++i) {
    if (dec[i].pause) {
      raw.push_back(mons[i].info.id);
      if (dec[i].window >= 0 && wins[static_cast<size_t>(dec[i].window)].screenCapture)
        capturePause = true;
    }
    MonitorDiag d;
    d.id = mons[i].info.id;
    d.rect = mons[i].info.rect;
    d.work = mons[i].info.work;
    d.scale = mons[i].info.scale;
    d.primary = mons[i].info.primary;
    d.decision = dec[i];
    if (dec[i].window >= 0 && static_cast<size_t>(dec[i].window) < hwnds.size()) {
      HWND h = hwnds[static_cast<size_t>(dec[i].window)];
      DWORD pid = 0;
      GetWindowThreadProcessId(h, &pid);
      d.exe = ProcessName(pid);
      d.window = DescribeWindow(h);
    }
    key += d.id + "=" + PauseReasonName(d.decision.reason) + (d.decision.pause ? "+" : "-") + d.exe + "/" +
           d.decision.rule + ";";
    diag.push_back(std::move(d));
  }
  diag_ = std::move(diag);
  HWND fg = GetForegroundWindow();
  diagFg_ = DescribeWindow(fg ? GetAncestor(fg, GA_ROOT) : nullptr);
  bool diagChanged = key != diagLastKey_;
  if (diagChanged) {
    diagLastKey_ = key;
    for (const std::string& line : DiagnosticsLines()) diagHistory_.push_back(LocalTimeText(false) + " " + line);
    while (diagHistory_.size() > kDiagHistory) diagHistory_.pop_front();
  }
  std::sort(raw.begin(), raw.end());

  const bool captureFinished = capturePauseActive_ && !capturePause;
  capturePauseActive_ = capturePause;
  // Hiding must feel instant: the moment a monitor becomes paused, apply the
  // new set in this very frame (no debounce, no fade). Only resuming waits for
  // the debounce so alt-tabbing does not make the snow flicker.
  bool newlyPaused = false;
  {
    const std::vector<std::string>& applied = fsDebounce_.applied();
    for (const auto& id : raw)
      if (std::find(applied.begin(), applied.end(), id) == applied.end()) newlyPaused = true;
  }
  // A dismissed/cloaked capture is not an Alt+Tab transition; resume without delay.
  if (immediate || newlyPaused || captureFinished) fsDebounce_.reset(raw);
  else fsDebounce_.update(Now(), raw);
  double due = fsDebounce_.pendingIn(Now());
  if (due >= 0) SetTimer(hwnd_, T_FS_DEBOUNCE, static_cast<UINT>(due * 1000.0) + 15, nullptr);
  else KillTimer(hwnd_, T_FS_DEBOUNCE);
  if (hiddenMonitors_ == fsDebounce_.applied()) {
    if (diagChanged && state_.settings.debugOverlay) PushConfig();  // debug layer shows the decision
    return;
  }
  hiddenMonitors_ = fsDebounce_.applied();
  std::string list;
  for (const auto& d : diag_)
    if (std::find(hiddenMonitors_.begin(), hiddenMonitors_.end(), d.id) != hiddenMonitors_.end())
      list += (list.empty() ? "" : ", ") + d.id + " (" + PauseReasonName(d.decision.reason) +
              (d.exe.empty() ? "" : ", " + d.exe) + ")";
  Log("fullscreen: %zu monitor(s) paused%s%s (shell %s)", hiddenMonitors_.size(), list.empty() ? "" : ": ",
      list.c_str(), diagShell_.c_str());
  PushConfig();
}

std::vector<std::string> App::DiagnosticsLines() const {
  std::vector<std::string> out;
  for (const auto& d : diag_) {
    bool applied = std::find(hiddenMonitors_.begin(), hiddenMonitors_.end(), d.id) != hiddenMonitors_.end();
    out.push_back(Fmt("mon=%s rect=%s work=%s scale=%.2f decision=%s pause=%s applied=%s rule=\"%s\" window=%s | "
                      "fg=%s | shell=%s",
                      d.id.c_str(), RectText(d.rect).c_str(), RectText(d.work).c_str(), static_cast<double>(d.scale),
                      PauseReasonName(d.decision.reason), d.decision.pause ? "yes" : "no",
                      applied ? "hidden" : "shown", d.decision.rule, d.window.empty() ? "none" : d.window.c_str(),
                      diagFg_.c_str(), diagShell_.c_str()));
  }
  return out;
}

std::string App::DiagnosticsReport() const {
  const Settings& s = state_.settings;
  std::string r = "Desktop Snow diagnostics\r\n========================\r\n";
  r += Fmt("Build: %s   Windows build: %lu   Time: %s\r\n", SNOW_BUILD_ID, OsBuild(), LocalTimeText(true).c_str());
  std::string off;
  for (const auto& id : s.disabledMonitors) off += (off.empty() ? "" : ",") + id;
  r += Fmt("Settings: enabled=%d pauseFullscreen=%d pauseMaximized=%d pauseOnBattery=%d batterySaver=%d "
           "snowOnTaskbar=%d debugOverlay=%d disabledMonitors=[%s]\r\n",
           s.enabled, s.pauseFullscreen, s.pauseMaximized, s.pauseOnBattery, s.batterySaver, s.piles.onTaskbar,
           s.debugOverlay, off.c_str());
  r += Fmt("State: systemPaused=%d displayOff=%d pausedForHour=%d onBattery=%d remote=%d decorate=%d\r\n",
           systemPaused_, displayOff_, pauseUntil_ > 0, onBattery_, remote_, decorate_);
  r += "\r\nCurrent pause decision per monitor:\r\n";
  for (const std::string& line : DiagnosticsLines()) r += "  " + line + "\r\n";
  r += "\r\nTop-level windows in z-order (first 20 candidates):\r\n";
  std::vector<HWND> hwnds;
  std::vector<FsWindow> wins = FullscreenCandidates(hwnds);
  for (size_t i = 0; i < hwnds.size() && i < 20; ++i) {
    RECT fr{wins[i].frame.left, wins[i].frame.top, wins[i].frame.right, wins[i].frame.bottom};
    r += Fmt("  %2zu %s%s\r\n", i, DescribeWindow(hwnds[i], &fr).c_str(), wins[i].foreground ? " foreground" : "");
  }
  r += "\r\nRecent decision changes (newest last):\r\n";
  for (const std::string& line : diagHistory_) r += "  " + line + "\r\n";
  return r;
}

void App::CopyDiagnostics() {
  std::wstring text = Widen(DiagnosticsReport());
  bool ok = false;
  if (OpenClipboard(hwnd_)) {
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
      if (void* p = GlobalLock(mem)) {
        memcpy(p, text.c_str(), bytes);
        GlobalUnlock(mem);
        ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
      }
      if (!ok) GlobalFree(mem);
    }
    CloseClipboard();
  }
  Log("diagnostics: copied to clipboard (%s)", ok ? "ok" : "FAILED");
  Balloon(ok ? UiTr(UiStr::DiagCopied, lang_) : UiTr(UiStr::DiagSaveFailed, lang_));
}

void App::SaveDiagnostics() {
  SYSTEMTIME st;
  GetLocalTime(&st);
  wchar_t name[64];
  swprintf(name, 64, L"\\diagnostics-%04u%02u%02u-%02u%02u%02u.txt", st.wYear, st.wMonth, st.wDay, st.wHour,
           st.wMinute, st.wSecond);
  std::wstring path = LogDir() + name;
  std::string text = DiagnosticsReport();
  bool ok = WriteTextFile(std::filesystem::path(path), text);
  Log("diagnostics: saved to %s (%s)", Narrow(path).c_str(), ok ? "ok" : "FAILED");
  if (!ok) {
    Balloon(UiTr(UiStr::DiagSaveFailed, lang_));
    return;
  }
  std::wstring args = L"/select,\"" + path + L"\"";
  ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
  Balloon(std::string(UiTr(UiStr::DiagSaved, lang_)) + " " + Narrow(path));
}

void App::QuickForegroundPause() {
  if (opts_.harness) return;
  if (!state_.settings.pauseFullscreen && !state_.settings.pauseMaximized) return;
  // During a capture, poll rapidly even without new WinEvents or a foreground
  // change. DWM can cloak an HWND without destroying it.
  if (capturePauseActive_) {
    CheckFullscreen();
    return;
  }
  HWND fg = GetForegroundWindow();
  fg = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
  if (!fg || fg == hwnd_ || (settingsWnd_.Hwnd() && fg == settingsWnd_.Hwnd()) ||
      !IsWindowVisible(fg) || IsIconic(fg)) return;
  RECT wr{};
  if (!GetWindowRect(fg, &wr) || wr.right - wr.left < 2 || wr.bottom - wr.top < 2) return;
  const HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
  for (const auto& m : EnumerateMonitors()) {
    if (m.handle != mon) continue;
    const bool maxed = state_.settings.pauseMaximized && IsZoomed(fg);
    const bool coversWork = state_.settings.pauseMaximized && wr.left <= m.info.work.left &&
                            wr.top <= m.info.work.top && wr.right >= m.info.work.right &&
                            wr.bottom >= m.info.work.bottom;
    const bool full = state_.settings.pauseFullscreen && wr.left <= m.info.rect.left &&
                      wr.top <= m.info.rect.top && wr.right >= m.info.rect.right &&
                      wr.bottom >= m.info.rect.bottom;
    if ((maxed || coversWork || full) &&
        std::find(hiddenMonitors_.begin(), hiddenMonitors_.end(), m.info.id) == hiddenMonitors_.end()) {
      // Resolve the real state in the same path used by WinEvents and the
      // fallback poll. A speculative hide here can outlive its HWND forever.
      CheckFullscreen();
    }
    break;
  }
}

void App::RegisterHotkeys() {
  UnregisterHotkeys();
  if (opts_.harness) return;
  UINT mods, vk;
  bool failed = false;
  if (ParseHotkey(state_.settings.hotkeyToggle, mods, vk))
    failed |= !RegisterHotKey(hwnd_, HK_TOGGLE, mods | MOD_NOREPEAT, vk);
  if (ParseHotkey(state_.settings.hotkeyDecorate, mods, vk))
    failed |= !RegisterHotKey(hwnd_, HK_DECORATE, mods | MOD_NOREPEAT, vk);
  if (failed) {
    Log("hotkey: registration failed (%lu)", GetLastError());
    if (!hotkeyFailedShown_) Balloon(T(Str::TipHotkeyFailed));
    hotkeyFailedShown_ = true;
  }
}

void App::UnregisterHotkeys() {
  UnregisterHotKey(hwnd_, HK_TOGGLE);
  UnregisterHotKey(hwnd_, HK_DECORATE);
}

// -------------------------------------------------------------------- tray

HICON App::MakeIcon(int size) {
  // Procedural snowflake: six arms with side branches, anti-aliased by distance.
  BITMAPV5HEADER bi{};
  bi.bV5Size = sizeof(bi);
  bi.bV5Width = size;
  bi.bV5Height = -size;
  bi.bV5Planes = 1;
  bi.bV5BitCount = 32;
  bi.bV5Compression = BI_BITFIELDS;
  bi.bV5RedMask = 0x00FF0000;
  bi.bV5GreenMask = 0x0000FF00;
  bi.bV5BlueMask = 0x000000FF;
  bi.bV5AlphaMask = 0xFF000000;
  void* bits = nullptr;
  HDC sdc = GetDC(nullptr);
  HBITMAP color = CreateDIBSection(sdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
  ReleaseDC(nullptr, sdc);
  if (!color || !bits) return LoadIconW(nullptr, IDI_APPLICATION);
  auto* px = static_cast<uint32_t*>(bits);
  float c = size / 2.f, R = size * 0.46f, w = std::max(1.f, size / 16.f);
  struct Seg { float x0, y0, x1, y1; };
  std::vector<Seg> segs;
  for (int k = 0; k < 6; ++k) {
    float a = k * kPi / 3.f;
    float dx = std::cos(a), dy = std::sin(a);
    segs.push_back({c, c, c + dx * R, c + dy * R});
    for (float t : {0.5f, 0.75f}) {
      float bx = c + dx * R * t, by = c + dy * R * t, bl = R * 0.28f * (1.1f - t * 0.4f);
      for (float s : {-1.f, 1.f}) {
        float ba = a + s * kPi / 4.f;
        segs.push_back({bx, by, bx + std::cos(ba) * bl, by + std::sin(ba) * bl});
      }
    }
  }
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      float px0 = x + 0.5f, py0 = y + 0.5f, dmin = 1e9f;
      for (const auto& s : segs) {
        float vx = s.x1 - s.x0, vy = s.y1 - s.y0;
        float t = clampf(((px0 - s.x0) * vx + (py0 - s.y0) * vy) / (vx * vx + vy * vy), 0.f, 1.f);
        float ex = s.x0 + vx * t - px0, ey = s.y0 + vy * t - py0;
        dmin = std::min(dmin, std::sqrt(ex * ex + ey * ey));
      }
      float a = clampf(w * 0.5f + 0.5f - dmin, 0.f, 1.f);
      // Light blue flake with a darker edge so it reads on light and dark taskbars.
      float core = clampf(w * 0.5f - dmin, 0.f, 1.f);
      float r = 0.35f + 0.65f * core, g = 0.55f + 0.45f * core, b = 0.85f + 0.15f * core;
      uint32_t A = static_cast<uint32_t>(a * 255.f);
      uint32_t Rr = static_cast<uint32_t>(r * a * 255.f), G = static_cast<uint32_t>(g * a * 255.f),
               B = static_cast<uint32_t>(b * a * 255.f);
      px[y * size + x] = (A << 24) | (Rr << 16) | (G << 8) | B;
    }
  }
  HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
  ICONINFO ii{};
  ii.fIcon = TRUE;
  ii.hbmColor = color;
  ii.hbmMask = mask;
  HICON icon = CreateIconIndirect(&ii);
  DeleteObject(color);
  DeleteObject(mask);
  return icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
}

void App::AddTrayIcon() {
  if (opts_.harness) return;
  if (!icon_) icon_ = MakeIcon(GetSystemMetrics(SM_CXSMICON));
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof(nid);
  nid.hWnd = hwnd_;
  nid.uID = 1;
  nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
  nid.uCallbackMessage = WM_APP_TRAY;
  nid.hIcon = icon_;
  std::wstring tip = W(T(Str::AppName)) + L" \x2014 " + W(T(Str::Tagline));
  wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
  Shell_NotifyIconW(NIM_DELETE, &nid);
  trayAdded_ = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
  nid.uVersion = NOTIFYICON_VERSION_4;
  Shell_NotifyIconW(NIM_SETVERSION, &nid);
  Log("tray: icon %s", trayAdded_ ? "added" : "FAILED");
}

void App::RemoveTrayIcon() {
  if (!trayAdded_) return;
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof(nid);
  nid.hWnd = hwnd_;
  nid.uID = 1;
  Shell_NotifyIconW(NIM_DELETE, &nid);
  trayAdded_ = false;
}

void App::Balloon(const std::string& text) {
  if (!trayAdded_) {
    Log("note: %s", text.c_str());
    return;
  }
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof(nid);
  nid.hWnd = hwnd_;
  nid.uID = 1;
  nid.uFlags = NIF_INFO;
  nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
  wcsncpy_s(nid.szInfoTitle, W(T(Str::AppName)).c_str(), _TRUNCATE);
  wcsncpy_s(nid.szInfo, Widen(text).c_str(), _TRUNCATE);
  Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void App::ShowMenu(POINT pt) {
  SyncStartup();
  const Settings& s = state_.settings;
  auto item = [](HMENU m, UINT id, const std::wstring& text, bool checked, bool isDefault = false) {
    MENUITEMINFOW mi{};
    mi.cbSize = sizeof(mi);
    mi.fMask = MIIM_ID | MIIM_STRING | MIIM_STATE | MIIM_FTYPE;
    mi.fType = MFT_STRING;
    mi.fState = (checked ? MFS_CHECKED : 0) | (isDefault ? MFS_DEFAULT : 0);
    mi.wID = id;
    mi.dwTypeData = const_cast<wchar_t*>(text.c_str());
    InsertMenuItemW(m, GetMenuItemCount(m), TRUE, &mi);
  };
  HMENU menu = CreatePopupMenu();
  item(menu, ID_ENABLED, W(T(Str::MenuEnabled)) + L"\t" + Widen(s.hotkeyToggle), s.enabled);
  item(menu, ID_SETTINGS, W(UiStr::TraySettings, lang_), false, true);
  item(menu, ID_STARTUP, W(UiStr::SettingStartup, lang_), s.launchAtStartup);
  item(menu, ID_AUTO_UPDATE, W(UiStr::AutoUpdate, lang_), s.autoUpdate);
  item(menu, ID_CHECK_UPDATE, W(UiStr::CheckUpdates, lang_), false);
  item(menu, ID_SUMMON_SNOWPLOW, W(UiStr::BtnSummonSnowplow, lang_), false);
  bool paused = pauseUntil_ > 0;
  item(menu, ID_PAUSE_HOUR, W(paused ? UiStr::TrayResume : UiStr::TrayPauseHour, lang_), false);
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  item(menu, ID_QUIT, W(T(Str::MenuQuit)), false);

  // Required for the menu to close when the user clicks elsewhere (documented quirk).
  SetForegroundWindow(hwnd_);
  UINT flags = TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY;
  flags |= GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
  UINT cmd = TrackPopupMenuEx(menu, flags, pt.x, pt.y, hwnd_, nullptr);
  PostMessageW(hwnd_, WM_NULL, 0, 0);
  DestroyMenu(menu);
  if (cmd) OnCommand(cmd);
}

void App::OnCommand(UINT id) {
  switch (id) {
    case ID_ENABLED: {
      Settings s = state_.settings;
      s.enabled = !s.enabled;
      ApplySettings(s);
      break;
    }
    case ID_STARTUP:
    case ID_AUTO_UPDATE: {
      SyncStartup();
      Settings s = state_.settings;
      if (id == ID_STARTUP) s.launchAtStartup = !s.launchAtStartup;
      else s.autoUpdate = !s.autoUpdate;
      ApplySettings(s);
      break;
    }
    case ID_CHECK_UPDATE: CheckUpdates(true); break;
    case ID_SETTINGS: SyncStartup(); settingsWnd_.Show(); break;
    case ID_PAUSE_HOUR: SetPauseHour(pauseUntil_ <= 0); break;
    case ID_SUMMON_SNOWPLOW: engine_.TriggerSnowplow(); break;
    case ID_QUIT: DestroyWindow(hwnd_); break;
  }
}

void App::SetPauseHour(bool on) {
  pauseUntil_ = on ? Now() + 3600.0 : 0;
  if (on) SetTimer(hwnd_, T_PAUSE_HOUR, 3600 * 1000, nullptr);
  else KillTimer(hwnd_, T_PAUSE_HOUR);
  Log("pause for 1 hour: %s", on ? "on" : "off");
  PushConfig();
  if (settingsWnd_.IsOpen()) settingsWnd_.Refresh();
}

// --------------------------------------------------------- settings window

void App::SyncStartup() {
  const bool enabled = AutostartEnabled();
  if (enabled == state_.settings.launchAtStartup) return;
  state_.settings.launchAtStartup = enabled;
  if (settingsWnd_.IsOpen()) settingsWnd_.Refresh();
}

void App::ArmAutomaticUpdateTimer(uint64_t nowMs) {
  const auto delay = updateSchedule_.WaitMs(nowMs);
  if (delay) {
    if (!SetTimer(hwnd_, T_UPDATE_AUTO, std::max<uint32_t>(1, *delay), nullptr))
      Log("update: could not schedule the next automatic check");
  } else {
    KillTimer(hwnd_, T_UPDATE_AUTO);
  }
}

void App::SyncAutomaticUpdateTimer() {
  const auto now = GetTickCount64();
  updateSchedule_.SetEnabled(opts_.interactive && state_.settings.autoUpdate, now);
  ArmAutomaticUpdateTimer(now);
}

void App::CheckUpdates(bool manual) {
  if (!opts_.interactive) {
    if (manual) Balloon(UiTr(UiStr::OfflineMode, lang_));
    return;
  }
  if (checking_.valid() || staging_.valid() || prompting_) {
    if (manual) {
      manualCheck_ = true;
      Balloon(UiTr(UiStr::UpdateBusy, lang_));
    }
    return;
  }
  if (!manual && !state_.settings.autoUpdate) return;
  manualCheck_ = manual;
  try {
    checking_ = std::async(std::launch::async, CheckReleases);
    SetTimer(hwnd_, T_UPDATE_POLL, 200, nullptr);
  } catch (const std::exception& e) {
    Log("update: %s", e.what());
    if (manual) {
      const std::wstring message = W(UiStr::UpdateError, lang_) + L"\n\n" + Widen(e.what());
      MessageBoxW(hwnd_, message.c_str(), L"Desktop Snow", MB_OK | MB_ICONERROR | MB_TOPMOST);
    }
  }
}

void App::PollUpdate() {
  using namespace std::chrono_literals;
  if (!opts_.interactive || prompting_) return;
  const bool installing = staging_.valid();
  try {
    if (installing) {
      if (staging_.wait_for(0ms) != std::future_status::ready) return;
      KillTimer(hwnd_, T_UPDATE_POLL);
      LaunchInstaller(staging_.get());
      DestroyWindow(hwnd_);  // normal WM_DESTROY cleanup posts WM_QUIT
      return;
    }
    if (!checking_.valid() || checking_.wait_for(0ms) != std::future_status::ready) return;
    KillTimer(hwnd_, T_UPDATE_POLL);
    const auto release = checking_.get();
    if (!manualCheck_ && !state_.settings.autoUpdate) return;
    const HWND owner = settingsWnd_.IsOpen() ? settingsWnd_.Hwnd() : hwnd_;
    // A rebuild keeps the number but changes the tag (v1.2.37-dent-pre after
    // v1.2.37-pre), so a same-number tag different from ours is an update.
    const bool newer = NewerVersion(release.tag, SNOW_VERSION) ||
                       (SameVersionNumber(release.tag, SNOW_VERSION) && release.tag != SNOW_VERSION);
    if (!newer) {
      if (manualCheck_) MessageBoxW(owner, W(UiStr::UpToDate, lang_).c_str(), L"Desktop Snow",
                                    MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
      return;
    }
    if (!updatePromptSession_.ShouldOffer(release, manualCheck_)) return;
    auto message = W(UiStr::UpdatePrompt, lang_);
    message.replace(message.find(L"{version}"), 9, Widen(release.tag));
    prompting_ = true;
    const int answer = MessageBoxW(owner, message.c_str(), L"Desktop Snow",
                                   MB_YESNO | MB_ICONINFORMATION | MB_TOPMOST | MB_DEFBUTTON2);
    prompting_ = false;
    if (!IsWindow(hwnd_)) return;
    if (answer != IDYES) {
      updatePromptSession_.Decline(release);
      return;
    }
    staging_ = std::async(std::launch::async, StageRelease, release);
    SetTimer(hwnd_, T_UPDATE_POLL, 200, nullptr);
  } catch (const std::exception& e) {
    KillTimer(hwnd_, T_UPDATE_POLL);
    Log("update: %s", e.what());
    if (manualCheck_ || installing) {
      const std::wstring message = W(UiStr::UpdateError, lang_) + L"\n\n" + Widen(e.what());
      MessageBoxW(hwnd_, message.c_str(), L"Desktop Snow", MB_OK | MB_ICONERROR | MB_TOPMOST);
    }
  }
}

void App::InitSettingsWindow() {
  SettingsHost host;
  host.get = [this] {
    state_.settings.launchAtStartup = AutostartEnabled();
    return state_.settings;
  };
  host.set = [this](const Settings& s) { ApplySettings(s); };
  host.action = [this](UiAction a) { SettingsAction(a); };
  host.monitors = [] {
    std::vector<UiMonitor> out;
    for (const auto& m : EnumerateMonitors()) {
      UiMonitor u;
      u.id = m.info.id;
      u.width = m.info.rect.width();
      u.height = m.info.rect.height();
      u.scale = m.info.scale;
      u.primary = m.info.primary;
      out.push_back(u);
    }
    return out;
  };
  host.status = [this] { return Status(); };
  host.setDiagnosticsLogging = [this](bool on) {
    diagLogging_ = on;
    Log("diagnostics logging %s (settings window)", on ? "on" : "off");
  };
  host.hotkeyCapture = [this](bool capturing) {
    if (capturing) UnregisterHotkeys();
    else RegisterHotkeys();
  };
  host.lang = [this] { return lang_; };
  host.trackWindow = [this](HWND hwnd) { tracker_.SetSettingsWindow(hwnd); };
  settingsWnd_.Init(GetModuleHandleW(nullptr), std::move(host));
}

void App::ApplySettings(Settings s) {
  const Settings old = state_.settings;
  Sanitize(s);
  if (s.launchAtStartup != old.launchAtStartup) {
    if (!opts_.interactive || !SetAutostart(s.launchAtStartup))
      Balloon(UiTr(opts_.interactive ? UiStr::StartupError : UiStr::OfflineMode, lang_));
  }
  s.launchAtStartup = AutostartEnabled();
  state_.settings = s;
  if (s.autoUpdate != old.autoUpdate) SyncAutomaticUpdateTimer();
  RefreshSystemState();
  if (s.language != old.language) AddTrayIcon();  // tooltip language
  if (s.hotkeyToggle != old.hotkeyToggle || s.hotkeyDecorate != old.hotkeyDecorate) RegisterHotkeys();
  // The user asked: no debounce.
  if (s.pauseFullscreen != old.pauseFullscreen || s.pauseMaximized != old.pauseMaximized) CheckFullscreen(true);
  PushConfig();
  ScheduleSave();
  if (settingsWnd_.IsOpen()) settingsWnd_.Refresh();
}

void App::SettingsAction(UiAction a) {
  switch (a) {
    case UiAction::CheckUpdates: CheckUpdates(true); break;
    case UiAction::FrostPreset:
      AddFrostPreset(state_.decor);
      PushDecor();
      engine_.Command(EngineCommand::Frost);
      ScheduleSave();
      break;
    case UiAction::Decorate:
      settingsWnd_.Hide();
      EnterDecorate();
      break;
    case UiAction::ClearSnow: engine_.Command(EngineCommand::ClearSnow); break;
    case UiAction::ClearDecorations:
      // Everything: trees with their ornaments, snowmen and free-standing
      // decorations, plus every rolled snowball.
      ClearAllDecorations(state_.decor);
      engine_.Command(EngineCommand::ClearSnowballs);
      PushDecor();
      ScheduleSave();
      break;
    case UiAction::ClearSnowmen:
      // Only snowmen (placed and rolled), trees and other decorations stay.
      ClearSnowmenOnly(state_.decor);
      engine_.Command(EngineCommand::ClearSnowballs);
      PushDecor();
      ScheduleSave();
      break;
    case UiAction::Santa: engine_.Command(EngineCommand::Santa); break;
    case UiAction::Train: engine_.Command(EngineCommand::Train); break;
    case UiAction::Snowplow: engine_.TriggerSnowplow(); break;
    case UiAction::Yeti: engine_.Command(EngineCommand::Yeti); break;
    case UiAction::CopyDiagnostics: CopyDiagnostics(); break;
    case UiAction::SaveDiagnostics: SaveDiagnostics(); break;
    case UiAction::OpenSettingsFolder:
      ShellExecuteW(nullptr, L"open", AppDataDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
      break;
    case UiAction::OpenLogFolder: ShellExecuteW(nullptr, L"open", LogDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
    case UiAction::ResetDefaults: {
      Settings s = state_.settings;
      ResetToDefaults(s);
      Log("settings: reset to defaults");
      ApplySettings(s);
      break;
    }
  }
}

UiStatus App::Status() {
  UiStatus st;
  const Settings& s = state_.settings;
  for (size_t i = 0; i < diag_.size(); ++i) {
    const MonitorDiag& d = diag_[i];
    std::string line = Fmt("%s %zu%s: ", UiTr(UiStr::StatusMonitor, lang_), i + 1, d.primary ? " *" : "");
    bool off = std::find(s.disabledMonitors.begin(), s.disabledMonitors.end(), d.id) != s.disabledMonitors.end();
    bool hidden = std::find(hiddenMonitors_.begin(), hiddenMonitors_.end(), d.id) != hiddenMonitors_.end();
    if (!s.enabled) line += UiTr(UiStr::StatusSnowOff, lang_);
    else if (pauseUntil_ > 0) line += UiTr(UiStr::StatusPausedHour, lang_);
    else if (systemPaused_ || displayOff_) line += UiTr(UiStr::StatusPausedSystem, lang_);
    else if (s.pauseOnBattery && onBattery_) line += UiTr(UiStr::StatusPausedBattery, lang_);
    else if (off) line += UiTr(UiStr::StatusMonitorOff, lang_);
    else if (hidden && d.decision.reason == PauseReason::Maximized) line += UiTr(UiStr::StatusPausedMaximized, lang_);
    else if (hidden) line += UiTr(UiStr::StatusPausedFullscreen, lang_);
    else line += UiTr(UiStr::StatusSnowing, lang_);
    if (!d.exe.empty()) line += " (" + d.exe + ")";
    st.pauseLines.push_back(Widen(line));
  }
  st.trees = static_cast<int>(state_.decor.trees.size());
  st.maxTrees = kMaxTrees;
  st.snowmen = static_cast<int>(state_.decor.snowmen.size());
  st.maxSnowmen = kMaxSnowmen;
  st.diagnosticsLogging = DiagnosticsLogging();
  st.pausedForHour = pauseUntil_ > 0;
  st.fps = engine_.Fps();
  st.build = SNOW_VERSION " / " SNOW_BUILD_ID;
  return st;
}

// ---------------------------------------------------------- decorate mode

void App::UpdateCatcherRegions(bool fresh) {
  if (catchers_.empty()) return;
  std::vector<MaskPart> bodies;
  if (fresh) {
    // A maximized app can pause the renderer, or a new foreground window
    // can exist before the tracker has published the next frame.
    SampleDesktopMask(settingsWnd_.Hwnd(),bodies);
  } else engine_.GetDesktopMask(bodies);
  for (HWND h : catchers_) {
    const HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT raw{};
    if (!GetMonitorInfoW(mon, &mi) || !GetWindowRect(h, &raw)) continue;
    const RectI monitor(raw.left, raw.top, raw.right, raw.bottom);
    const RectI work(mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom);
    const float dpi = MonitorScale(mon);
    const auto pad = [](RectI r) { return RectI(r.left-8, r.top-8, r.right+8, r.bottom+8); };
    // The palette/help uses the desktop region already present in 'work'.
    // Re-unioning its bounds here would steal native app input through a hole.
    std::vector<RectI> ui;
    const auto sel = SelectionControls(mon, work, dpi);
    if (!sel.toolbar.empty() && !dragging_) ui.push_back(sel.toolbar);
    if (colorPopup_.open && work.contains(colorPopup_.at.x, colorPopup_.at.y))
      ui.push_back(pad(LayoutColorPicker(colorPopup_.at.x, colorPopup_.at.y, work, dpi).bar));
    auto& prev = catcherClips_[h];
    if (prev.ready && prev.bodies == bodies && prev.ui == ui && prev.work == work) continue;
    HRGN clip = DesktopInputRegion(monitor, work, bodies, ui);
    if (!clip) continue;
    if (!SetWindowRgn(h, clip, TRUE)) { DeleteObject(clip); continue; }
    prev = {bodies, std::move(ui), work, true};
  }
}

void App::EnterDecorate() {
  if (decorate_ || opts_.harness) return;
  CancelCatcherGesture();
  decorate_ = true;
  tool_ = Tool::Tree;
  colorPopup_ = ColorPopup();
  RestoreHoverPreview();
  std::vector<HWND> overlays = engine_.OverlayWindows();
  std::vector<MonitorHandle> mons = EnumerateMonitors();
  std::wstring cls = L"DesktopSnowDecorate." + opts_.instance;
  for (size_t i = 0; i < mons.size(); ++i) {
    const RectI& r = mons[i].info.rect;
    HWND h = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, cls.c_str(), L"Desktop Snow - decorate",
                             WS_POPUP, r.left, r.top, r.width(), r.height(), nullptr, nullptr,
                             GetModuleHandleW(nullptr), nullptr);
    if (!h) continue;
    // Faint dim on editable desktop space. Native region holes leave apps interactive.
    SetLayeredWindowAttributes(h, 0, 48, LWA_ALPHA);
    HWND above = (i < overlays.size() && IsWindowVisible(overlays[i])) ? overlays[i] : HWND_TOPMOST;
    catchers_.push_back(h);
    UpdateCatcherRegions(true);
    SetWindowPos(h, above, r.left, r.top, r.width(), r.height(), SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
  }
  // Opening edit mode while another app has focus (e.g. by hotkey) must
  // leave that app alone. Esc is handled once the desktop editor has focus.
  const HWND fg=GetForegroundWindow();
  const auto clsName=fg?WindowClass(fg):std::string{};
  DWORD pid=0;if(fg)GetWindowThreadProcessId(fg,&pid);
  if(!catchers_.empty() && (!fg || pid==GetCurrentProcessId() || clsName=="Progman" || clsName=="WorkerW")) {
    for(HWND h:catchers_) {
      HRGN r=CreateRectRgn(0,0,0,0);
      if(!r)continue;
      const int kind=GetWindowRgn(h,r);DeleteObject(r);
      if(kind==SIMPLEREGION || kind==COMPLEXREGION) {SetForegroundWindow(h);break;}
    }
  }
  PushConfig();
}

void App::ExitDecorate() {
  if (!decorate_) return;
  RestoreHoverPreview();
  colorPopup_ = ColorPopup();
  decorate_ = false;
  CancelCatcherGesture();
  if(std::find(catchers_.begin(),catchers_.end(),GetCapture())!=catchers_.end())ReleaseCapture();
  for (HWND h : catchers_) DestroyWindow(h);
  catchers_.clear();
  catcherClips_.clear();
  hoverId_ = 0;
  decorSelection_ = {};
  PushConfig();
  SaveNow();
}

int App::HitItem(POINT pt, std::vector<DecorLayoutItem>& layout, bool& isTree) {
  if (engine_.DesktopPointCovered(pt)) return -1;  // never pick a hidden object through an app
  engine_.GetDecorLayout(layout);
  const Vec2 point(static_cast<float>(pt.x), static_cast<float>(pt.y));
  // Frontmost items take precedence; the native overlay remains click-through
  // outside the editor. Use the painted shapes, not their layout rectangles.
  for (int pass = 0; pass < 2; ++pass) {
    for (size_t i = layout.size(); i-- > 0;) {
      const auto& it = layout[i];
      if (!it.visible || (it.cls == 0) != (pass == 1)) continue;
      const Vec2 base(it.baseX, it.baseY);
      if (it.cls == 1) {
        if (!it.snowman.contains(point)) continue;
      } else if (it.cls == 2) {
        FreeDecor shape;
        shape.kind = it.freeKind;
        shape.variant = it.freeVariant;
        if (IsFrostSlot(it.frostSlot) ? !DecorItemBounds(it).containsF(point.x,point.y) : !FreeDecorHit(shape, base, it.height, point)) continue;
      } else if (DecorSelectionAt(it, pt).attachment == kWholeDecor) {
        float u, v;
        if (!TreeScreenToLocal(base, it.height, point, u, v)) continue;
        const bool trunk = v >= 0.86f && std::fabs(u - 0.5f) < 0.1f;
        if (!TreeFoliageContains(u, v) && !trunk) continue;
      }
      isTree = it.cls == 0;
      return static_cast<int>(i);
    }
  }
  return -1;
}

DecorSelection App::DecorSelectionAt(const DecorLayoutItem& item, POINT pt) const {
  if (item.cls == 0) {
    for (const auto& t : state_.decor.trees)
      if (t.id == item.id)
        return {item.id, HitTreeAttachment(t, {item.baseX, item.baseY}, item.height,
                                          {static_cast<float>(pt.x), static_cast<float>(pt.y)})};
  }
  return {item.id, kWholeDecor};
}

DecorSelectionLayout App::SelectionControls(HMONITOR monitor, const RectI& work, float dpi) {
  if (!decorSelection_.id) return {};
  std::vector<DecorLayoutItem> layout;
  engine_.GetDecorLayout(layout);
  for (const auto& it : layout) {
    if (it.id != decorSelection_.id || !it.visible) continue;
    if (MonitorFromPoint(POINT{static_cast<LONG>(it.baseX), static_cast<LONG>(it.baseY) - 1},
                         MONITOR_DEFAULTTONEAREST) != monitor) return {};
    RectI bounds = DecorItemBounds(it);
    if (decorSelection_.attachment != kWholeDecor) {
      for (const auto& tree : state_.decor.trees)
        if (tree.id == it.id)
          bounds = TreeAttachmentBounds(tree, decorSelection_.attachment, {it.baseX, it.baseY}, it.height);
    }
    return LayoutDecorSelection(bounds, work, dpi);
  }
  return {};
}

void App::ResizeDecorSelection(DecorSelection target, float steps) {
  if (!ResizePlacedDecor(state_.decor, target, steps)) return;
  decorSelection_ = target;
  PushDecor();
  PushConfig();
  ScheduleSave();
}

bool App::AnchorAt(POINT pt, WindowAnchor& anchor, float& relX, bool* overWindow) {
  if (overWindow) *overWindow = false;
  anchor = WindowAnchor();
  auto snap = tracker_.Snapshot();
  if (snap) {
    for (const auto& w : snap->windows) {
      const RECT& r = w.frame;
      int above = static_cast<int>(60 * w.scale);
      if (pt.x < r.left || pt.x >= r.right || pt.y < r.top - above || pt.y >= r.bottom) continue;
      if (w.isTaskbar && w.holdsSnow) break;
      if (!w.holdsSnow) {
        if (pt.y >= r.top) break;  // inside a window that cannot hold snow (e.g. maximised)
        continue;
      }
      anchor.hwnd = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(w.hwnd));
      anchor.process = w.process;
      anchor.className = w.className;
      anchor.title = w.title;
      relX = clampf(static_cast<float>(pt.x - r.left) / std::max(1L, r.right - r.left), 0.f, 1.f);
      if (overWindow) *overWindow = true;
      return true;
    }
  }
  // Safe fallback: the taskbar (or the bottom of the screen).
  anchor.taskbar = true;
  HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  GetMonitorInfoW(mon, &mi);
  relX = clampf(static_cast<float>(pt.x - mi.rcMonitor.left) / std::max(1L, mi.rcMonitor.right - mi.rcMonitor.left),
                0.f, 1.f);
  return true;
}

void App::OpenColorPicker(int target, uint32_t snowmanId, uint32_t freeId, POINT at, int selected, int ornament) {
  colorPopup_.open = true;
  colorPopup_.target = target;
  colorPopup_.snowmanId = snowmanId;
  colorPopup_.freeId = freeId;
  colorPopup_.ornament = ornament;
  colorPopup_.at = at;
  colorPopup_.selected = selected;
  PushConfig();
}

void App::OpenSelectedDecorColor(uint32_t id, POINT at, int ornament) {
  RestoreHoverPreview();
  DecorState& d = state_.decor;
  auto open = [&](DecorColorPart part) {
    auto* slot = DecorColorSlot(d, part, id, ornament);
    if (!slot) return false;
    OpenColorPicker(static_cast<int>(part), 0, id, at, *slot, ornament);
    return true;
  };
  if (ornament == kTreeStar && open(DecorColorPart::Star)) return;
  if (ornament == kTreeLights && open(DecorColorPart::Lights)) return;
  if (ornament >= 0 && open(DecorColorPart::Ornament)) return;
  if (tool_ == Tool::Lights && open(DecorColorPart::Lights)) return;
  if (tool_ == Tool::Star && open(DecorColorPart::Star)) return;
  if (open(DecorColorPart::Foliage) || open(DecorColorPart::Free)) return;
  open(tool_ == Tool::Scarf ? DecorColorPart::SnowmanScarf : DecorColorPart::SnowmanHat);
}

void App::ApplyPickerColor(int index) {
  const auto part = static_cast<DecorColorPart>(colorPopup_.target);
  const uint32_t id = colorPopup_.snowmanId ? colorPopup_.snowmanId : colorPopup_.freeId;
  RestoreHoverPreview();
  if (!SetPlacedDecorColor(state_.decor, part, id, index, colorPopup_.ornament)) return;
  colorPopup_.selected = index;
  // The same swatch is the default for the next decoration the user places.
  state_.settings.decorColor = index;
  PushConfig();
  PushDecor();
  ScheduleSave();
}

void App::RestoreHoverPreview() {
  if (!previewActive_) return;
  for (auto& s : state_.decor.snowmen) {
    if (s.id != previewSnowman_) continue;
    if (previewTool_ == 1) s.hat = previewSaved_;
    else if (previewTool_ == 2) s.scarf = previewSaved_;
  }
  previewActive_ = false;
  previewSnowman_ = 0;
}

void App::UpdateHoverPreview(uint32_t hover) {
  RestoreHoverPreview();
  if (!decorate_ || dragging_ || hover == 0) return;
  if (tool_ != Tool::Hat && tool_ != Tool::Scarf) return;
  for (auto& s : state_.decor.snowmen) {
    if (s.id != hover) continue;
    if (tool_ == Tool::Hat) {
      previewTool_ = 1;
      previewSaved_ = s.hat;
      s.hat = s.hat == 0 ? 1 : (s.hat % 3) + 1;
    } else {
      previewTool_ = 2;
      previewSaved_ = s.scarf;
      s.scarf = (s.scarf + 1) % kDecorColorCount;
    }
    previewActive_ = true;
    previewSnowman_ = s.id;
    PushDecor();
    break;
  }
}

void App::DecorClick(POINT pt) {
  DecorState& d = state_.decor;
  HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
  MONITORINFOEXW mi{};
  mi.cbSize = sizeof(mi);
  GetMonitorInfoW(mon, &mi);
  const RectI work(mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom);
  const float dpi = MonitorScale(mon);
  const std::string monId = Narrow(mi.szDevice);

  std::vector<DecorLayoutItem> layout;
  bool isTree = false;
  int hit = HitItem(pt, layout, isTree);
  const int cls = hit >= 0 ? layout[static_cast<size_t>(hit)].cls : -1;
  const uint32_t hitId = hit >= 0 ? layout[static_cast<size_t>(hit)].id : 0;
  auto findTree = [&](uint32_t id) -> TreeDecor* {
    for (auto& t : d.trees)
      if (t.id == id) return &t;
    return nullptr;
  };
  auto findSnowman = [&](uint32_t id) -> SnowmanDecor* {
    for (auto& s : d.snowmen)
      if (s.id == id) return &s;
    return nullptr;
  };
  auto findFree = [&](uint32_t id) -> FreeDecor* {
    for (auto& f : d.free)
      if (f.id == id) return &f;
    return nullptr;
  };
  TreeDecor* tree = cls == 0 ? findTree(hitId) : nullptr;
  SnowmanDecor* man = cls == 1 ? findSnowman(hitId) : nullptr;
  FreeDecor* freeItem = cls == 2 ? findFree(hitId) : nullptr;
  float u = 0, v = 0;
  if (tree) {
    const auto& it = layout[static_cast<size_t>(hit)];
    TreeScreenToLocal(Vec2(it.baseX, it.baseY), it.height, Vec2(static_cast<float>(pt.x), static_cast<float>(pt.y)), u, v);
  }
  auto spawnFree = [&](FreeKind kind, int color, int variant) -> FreeDecor* {
    if (std::count_if(d.free.begin(),d.free.end(),[](const FreeDecor& f){return !IsFrostSlot(f.frostSlot);}) >= kMaxFreeDecor) return nullptr;
    FreeDecor f;
    f.id = d.nextId++;
    f.kind = kind;
    f.monitor = monId;
    f.scale = 1.f;
    f.color = color;
    f.variant = variant;
    f.nx = clampf(static_cast<float>(pt.x - work.left) / static_cast<float>(std::max(1, work.width())), 0.02f, 0.98f);
    f.ny = clampf(static_cast<float>(pt.y - work.top) / static_cast<float>(std::max(1, work.height())), 0.02f, 0.98f);
    d.free.push_back(f);
    return &d.free.back();
  };
  const int preferredColor = state_.settings.decorColor;
  auto colorOr = [&](int fallback) { return preferredColor >= 0 ? preferredColor % kDecorColorCount : fallback; };
  bool changed = false;
  switch (tool_) {
    case Tool::Tree:
      if (!tree && !man && !freeItem) {
        if (static_cast<int>(d.trees.size()) >= kMaxTrees) {
          Balloon(T(Str::TipTreeLimit));
          break;
        }
        TreeDecor t;
        t.id = d.nextId++;
        t.monitor = monId;
        t.foliageColor = colorOr(-1);
        const float h = TreeHeightPx(1.f, dpi);
        const float baseX = clampf(static_cast<float>(pt.x), static_cast<float>(work.left) + 20.f * dpi,
                                   static_cast<float>(work.right) - 20.f * dpi);
        const float baseY = clampf(static_cast<float>(pt.y) + h * 0.5f, static_cast<float>(work.top) + h * 0.2f,
                                   static_cast<float>(work.bottom));
        t.nx = clampf((baseX - static_cast<float>(work.left)) / static_cast<float>(std::max(1, work.width())), 0.f, 1.f);
        t.ny = clampf((baseY - static_cast<float>(work.top)) / static_cast<float>(std::max(1, work.height())), 0.f, 1.f);
        d.trees.push_back(t);
        changed = true;
      }
      break;
    case Tool::Bauble:
    case Tool::CandyCane:
      if (tree && TreeFoliageContains(u, v) && static_cast<int>(tree->ornaments.size()) < kMaxOrnamentsPerTree) {
        Ornament o;
        o.kind = tool_ == Tool::Bauble ? OrnamentKind::Bauble : OrnamentKind::CandyCane;
        o.u = u;
        o.v = v;
        o.color = colorCycle_++ % kDecorColorCount;
        o.paletteColor = colorOr(-1);
        tree->ornaments.push_back(o);
        changed = true;
      } else if (!man && !tree && !freeItem) {
        if (spawnFree(tool_ == Tool::Bauble ? FreeKind::Bauble : FreeKind::CandyCane,
                      colorOr(colorCycle_++ % kDecorColorCount), 1))
          changed = true;
      }
      break;
    case Tool::Lights:
      if (tree) {
        tree->lights = !tree->lights;
        if (tree->lights) {
          if (tree->lightsColor < 0) tree->lightsColor = colorOr(-1);
          OpenColorPicker(static_cast<int>(DecorColorPart::Lights), 0, tree->id, pt, tree->lightsColor);
        }
        changed = true;
      }
      break;
    case Tool::Star:
      if (tree) {
        tree->star = !tree->star;
        if (tree->star) {
          if (tree->starColor < 0) tree->starColor = colorOr(-1);
          OpenColorPicker(static_cast<int>(DecorColorPart::Star), 0, tree->id, pt, tree->starColor);
        }
        changed = true;
      } else if (!man && !freeItem) {
        if (spawnFree(FreeKind::Star, colorOr(2), 1)) changed = true;
      }
      break;
    case Tool::Snowman:
      if (!man && !tree && !freeItem) {
        if (static_cast<int>(d.snowmen.size()) >= kMaxSnowmen) break;
        SnowmanDecor s;
        s.id = d.nextId++;
        const float h = SnowmanHeightPx(1.f, dpi);
        s.free = true;
        s.monitor = monId;
        const float baseX = clampf(static_cast<float>(pt.x), static_cast<float>(work.left) + 0.3f * h,
                                   static_cast<float>(work.right) - 0.3f * h);
        const float baseY = clampf(static_cast<float>(pt.y), static_cast<float>(work.top) + h,
                                   static_cast<float>(work.bottom));
        s.nx = clampf((baseX - static_cast<float>(work.left)) / static_cast<float>(std::max(1, work.width())), 0.f, 1.f);
        s.ny = clampf((baseY - static_cast<float>(work.top)) / static_cast<float>(std::max(1, work.height())), 0.f, 1.f);
        s.hat = 1;
        s.hatColor = state_.settings.decorColor >= 0 ? state_.settings.decorColor % kDecorColorCount
                                                     : colorCycle_ % kDecorColorCount;
        s.scarf = state_.settings.decorColor >= 0 ? state_.settings.decorColor % kDecorColorCount
                                                  : colorCycle_++ % kDecorColorCount;
        d.snowmen.push_back(s);
        changed = true;
      }
      break;
    case Tool::Hat:
      if (man) {
        if (previewActive_ && previewSnowman_ == man->id && previewTool_ == 1) {
          previewActive_ = false;  // commit the previewed hat
          previewSaved_ = man->hat;
        } else {
          man->hat = man->hat == 0 ? 1 : (man->hat % 3) + 1;
        }
        changed = true;
        OpenColorPicker(1, man->id, 0, pt, man->hatColor);
      } else if (!tree && !freeItem) {
        const int col = state_.settings.decorColor >= 0 ? state_.settings.decorColor % kDecorColorCount
                                                        : colorCycle_++ % kDecorColorCount;
        FreeDecor* f = spawnFree(FreeKind::Hat, col, (colorCycle_ % 3) + 1);
        if (f) {
          changed = true;
          OpenColorPicker(3, 0, f->id, pt, f->color);
        }
      }
      break;
    case Tool::Scarf:
      if (man) {
        if (previewActive_ && previewSnowman_ == man->id && previewTool_ == 2) {
          previewActive_ = false;
          previewSaved_ = man->scarf;
        }
        OpenColorPicker(2, man->id, 0, pt, man->scarf);
      } else if (!tree && !freeItem) {
        const int col = state_.settings.decorColor >= 0 ? state_.settings.decorColor % kDecorColorCount
                                                        : colorCycle_++ % kDecorColorCount;
        FreeDecor* f = spawnFree(FreeKind::Scarf, col, 1);
        if (f) {
          changed = true;
          OpenColorPicker(3, 0, f->id, pt, f->color);
        }
      }
      break;
    case Tool::Gift:
    case Tool::Wreath:
    case Tool::Stocking:
    case Tool::Bell:
      if (!tree && !man && !freeItem) {
        const auto kind = tool_ == Tool::Gift ? FreeKind::Gift : tool_ == Tool::Wreath ? FreeKind::Wreath :
                          tool_ == Tool::Stocking ? FreeKind::Stocking : FreeKind::Bell;
        const int fallback = tool_ == Tool::Bell ? 2 : 0;
        if (spawnFree(kind, colorOr(fallback), 1)) changed = true;
      }
      break;
    case Tool::Erase:
      if (freeItem) {
        const uint32_t id = freeItem->id;
        d.free.erase(std::remove_if(d.free.begin(), d.free.end(), [&](const FreeDecor& f) { return f.id == id; }),
                     d.free.end());
        changed = true;
      } else if (tree) {
        int best = -1;
        float bestD = 0.06f;
        for (size_t i = 0; i < tree->ornaments.size(); ++i) {
          float du = tree->ornaments[i].u - u, dv = (tree->ornaments[i].v - v) / 0.72f;
          float dd = std::sqrt(du * du + dv * dv);
          if (dd < bestD) {
            bestD = dd;
            best = static_cast<int>(i);
          }
        }
        if (best >= 0) tree->ornaments.erase(tree->ornaments.begin() + best);
        else if (tree->star && v < 0.12f) tree->star = false;
        else {
          uint32_t id = tree->id;
          d.trees.erase(std::remove_if(d.trees.begin(), d.trees.end(), [&](const TreeDecor& t) { return t.id == id; }),
                        d.trees.end());
        }
        changed = true;
      } else if (man) {
        uint32_t id = man->id;
        d.snowmen.erase(
            std::remove_if(d.snowmen.begin(), d.snowmen.end(), [&](const SnowmanDecor& s) { return s.id == id; }),
            d.snowmen.end());
        changed = true;
      }
      break;
    case Tool::Done:
    case Tool::Count:
      break;
  }
  if (changed) {
    PushDecor();
    ScheduleSave();
  }
}

void App::CancelCatcherGesture() {
  const bool moved=dragging_ || paletteDrag_;
  pressed_=dragging_=paletteDrag_=swallowUp_=false;
  dragKind_=DragKind::None;dragId_=0;dragSelection_={};
  if(moved)ScheduleSave();
}

LRESULT App::HandleCatcher(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_ERASEBKGND: {
      RECT rc;
      GetClientRect(h, &rc);
      FillRect(reinterpret_cast<HDC>(w), &rc, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
      return 1;
    }
    case WM_SETCURSOR:
      SetCursor(LoadCursorW(nullptr, hoverId_ ? IDC_HAND : IDC_CROSS));
      return TRUE;
    case WM_CAPTURECHANGED:
      if(!releasingCatcherCapture_)CancelCatcherGesture();
      return 0;
    case WM_CANCELMODE:
      CancelCatcherGesture();
      if(GetCapture()==h)ReleaseCapture();
      return 0;
    case WM_KEYDOWN:
      if (w == VK_ESCAPE) {
        if (colorPopup_.open) {
          colorPopup_.open = false;
          PushConfig();
        } else {
          ExitDecorate();
        }
      }
      return 0;
    case WM_RBUTTONUP:
      if (colorPopup_.open) {
        colorPopup_.open = false;
        PushConfig();
      } else {
        ExitDecorate();
      }
      return 0;
    case WM_LBUTTONDOWN:
    case WM_MOUSEMOVE:
    case WM_LBUTTONUP: {
      POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
      ClientToScreen(h, &pt);
      HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
      MONITORINFO mi{};
      mi.cbSize = sizeof(mi);
      GetMonitorInfoW(mon, &mi);
      const RectI work(mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom);
      const float dpi = MonitorScale(mon);
      const auto controls = dragging_ ? DecorSelectionLayout{} : SelectionControls(mon, work, dpi);
      auto overUi = [&](const PaletteLayout& pl, const RectI& hint) {
        if (controls.toolbar.contains(pt.x, pt.y)) return true;
        if(!engine_.DesktopPointCovered(pt)) {
          if(PaletteUiHit(pl,pt.x,pt.y,8))return true;
          if(pt.x>=hint.left-8 && pt.x<hint.right+8 && pt.y>=hint.top-8 && pt.y<hint.bottom+8)return true;
        }
        if (colorPopup_.open) {
          ColorPickerLayout cp = LayoutColorPicker(colorPopup_.at.x, colorPopup_.at.y, work, dpi);
          if (ColorPickerUiHit(cp, pt.x, pt.y, 8)) return true;
        }
        return false;
      };
      if (m == WM_MOUSEMOVE && paletteDrag_) {
        const int left = static_cast<int>(pt.x - paletteGrabX_);
        const int top = static_cast<int>(pt.y - paletteGrabY_);
        RectI moved(left, top, left + paletteBar_.width(), top + paletteBar_.height());
        RectI clamped = ClampPaletteRect(moved, work);
        if (clamped.left != state_.settings.paletteLeft || clamped.top != state_.settings.paletteTop) {
          state_.settings.paletteLeft = clamped.left;
          state_.settings.paletteTop = clamped.top;
          paletteBar_ = clamped;
          PushConfig();
        }
        return 0;
      }
      if (m == WM_LBUTTONDOWN) {
        // A tool's release can legitimately go to a newly foreground app.
        // Never apply that old swallowed release to the next desktop press.
        swallowUp_=false;
        // Colour picker first: it floats above everything.
        if (colorPopup_.open) {
          ColorPickerLayout cp = LayoutColorPicker(colorPopup_.at.x, colorPopup_.at.y, work, dpi);
          const int sw = ColorPickerHit(cp, pt.x, pt.y, 2);
          if (sw >= 0) {
            // Keep the popup open and still bound to the same hat/scarf: every
            // further swatch click recolours that item instead of falling
            // through to the canvas and spawning a duplicate.
            ApplyPickerColor(sw);
            swallowUp_ = true;
            return 0;
          }
          if (ColorPickerUiHit(cp, pt.x, pt.y, 8)) {
            swallowUp_ = true;  // inside the popup frame: keep it open if not on a swatch
            return 0;
          }
          colorPopup_.open = false;  // click outside closes it; the click continues
          PushConfig();
        }
        // The toolbar is a UI element: a press on it never reaches the canvas.
        PaletteLayout pl = LayoutPalette(work, dpi, state_.settings.paletteLeft, state_.settings.paletteTop);
        const RectI hint = HintRect(work, pl.bar, dpi);
        for (size_t action = 0; action < controls.buttons.size(); ++action) {
          if (!controls.buttons[action].contains(pt.x, pt.y)) continue;
          RestoreHoverPreview();
          if (action < 2) {
            ResizeDecorSelection(decorSelection_, action == 0 ? -1.f : 1.f);
          } else if (action == 2) {
            OpenSelectedDecorColor(decorSelection_.id, pt, decorSelection_.attachment);
          } else if (ErasePlacedDecor(state_.decor, decorSelection_)) {
            decorSelection_ = {};
            hoverId_ = 0;
            PushDecor();
            PushConfig();
            ScheduleSave();
          }
          swallowUp_ = true;
          return 0;
        }
        if (controls.toolbar.contains(pt.x, pt.y)) {
          swallowUp_ = true;
          return 0;
        }
        if(engine_.DesktopPointCovered(pt))return 0; // a moving app may have just covered the toolbar
        if (PaletteUiHit(pl, pt.x, pt.y, 6)) {
          Tool t;
          if (PaletteHit(pl, pt.x, pt.y, t)) {
            if (t == Tool::Done) {
              ExitDecorate();
            } else {
              RestoreHoverPreview();
              tool_ = t;
              hoverId_ = 0;
              PushDecor();
              PushConfig();
            }
          } else {
            // Free part of the bar (frame / gaps): drag the whole toolbar.
            paletteDrag_ = true;
            paletteGrabX_ = static_cast<float>(pt.x - pl.bar.left);
            paletteGrabY_ = static_cast<float>(pt.y - pl.bar.top);
            paletteBar_ = pl.bar;
            SetCapture(h);
          }
          swallowUp_ = true;
          return 0;
        }
        if (overUi(pl, hint) && !PaletteUiHit(pl, pt.x, pt.y, 8)) {
          swallowUp_ = true;  // the hint plate swallows clicks too
          return 0;
        }
        // Hat/scarf tool: a click on an existing snowman (its hat sits a little
        // above the body box) or on an already placed free hat/scarf selects it
        // and opens the colour popup again - never spawns a duplicate.
        if ((tool_ == Tool::Hat || tool_ == Tool::Scarf) && !engine_.DesktopPointCovered(pt)) {
          const FreeKind wantKind = tool_ == Tool::Hat ? FreeKind::Hat : FreeKind::Scarf;
          std::vector<DecorLayoutItem> lay;
          engine_.GetDecorLayout(lay);
          for (const auto& it : lay) {
            if (!it.visible || it.cls != 1) continue;
            if (pt.x < it.left - 8 || pt.x > it.right + 8) continue;
            if (pt.y < it.top - 0.34f * it.height || pt.y > it.bottom + 4) continue;
            for (auto& s : state_.decor.snowmen) {
              if (s.id != it.id) continue;
              hoverId_ = s.id;
              OpenColorPicker(tool_ == Tool::Hat ? 1 : 2, s.id, 0, pt,
                              tool_ == Tool::Hat ? s.hatColor : s.scarf);
              PushDecor();
              PushConfig();
              swallowUp_ = true;
              return 0;
            }
          }
          for (const auto& it : lay) {
            if (!it.visible || it.cls != 2) continue;
            if (pt.x < it.left - 8 || pt.x > it.right + 8 || pt.y < it.top - 8 || pt.y > it.bottom + 8) continue;
            for (auto& f : state_.decor.free) {
              if (f.id != it.id || f.kind != wantKind) continue;
              OpenColorPicker(3, 0, f.id, pt, f.color);
              swallowUp_ = true;
              return 0;
            }
          }
        }
        std::vector<DecorLayoutItem> layout;
        bool isTree = false;
        int hit = HitItem(pt, layout, isTree);
        pressed_ = true;
        dragging_ = false;
        pressPt_ = pt;
        dragSelection_ = hit >= 0 ? DecorSelectionAt(layout[static_cast<size_t>(hit)], pt) : DecorSelection{};
        dragId_ = dragSelection_.id;
        decorSelection_ = dragSelection_;
        PushConfig();
        if (hit >= 0) {
          const DecorLayoutItem& it = layout[static_cast<size_t>(hit)];
          dragKind_ = it.cls == 0 ? DragKind::Tree : (it.cls == 2 ? DragKind::Free : DragKind::Snowman);
          dragOffX_ = static_cast<float>(pt.x) - it.baseX;
          dragOffY_ = static_cast<float>(pt.y) - it.baseY;
        } else {
          dragKind_ = DragKind::None;
        }
        SetCapture(h);
        return 0;
      }
      if (m == WM_MOUSEMOVE) {
        PaletteLayout pl = LayoutPalette(work, dpi, state_.settings.paletteLeft, state_.settings.paletteTop);
        const RectI hint = HintRect(work, pl.bar, dpi);
        if (overUi(pl, hint)) {
          if (hoverId_ != 0 || previewActive_) {
            RestoreHoverPreview();
            hoverId_ = 0;
            PushDecor();
            PushConfig();
          }
          return 0;  // no hover ghost / no dragging under the UI
        }
        if (pressed_ && dragId_ && !dragging_ && (std::abs(pt.x - pressPt_.x) > 4 || std::abs(pt.y - pressPt_.y) > 4)) {
          dragging_ = true;
          RestoreHoverPreview();
        }
        if (dragging_) {
          DecorState& d = state_.decor;
          MONITORINFOEXW mi2{};
          mi2.cbSize = sizeof(mi2);
          GetMonitorInfoW(mon, &mi2);
          if (dragKind_ == DragKind::Tree) {
            for (auto& t : d.trees) {
              if (t.id != dragId_) continue;
              float hgt = TreeHeightPx(t.scale, dpi);
              float bx = clampf(static_cast<float>(pt.x) - dragOffX_, static_cast<float>(work.left) + 20.f * dpi,
                                static_cast<float>(work.right) - 20.f * dpi);
              float by = clampf(static_cast<float>(pt.y) - dragOffY_, static_cast<float>(work.top) + hgt * 0.15f,
                                static_cast<float>(work.bottom));
              t.monitor = Narrow(mi2.szDevice);
              t.nx = clampf((bx - static_cast<float>(work.left)) / static_cast<float>(std::max(1, work.width())), 0.f, 1.f);
              t.ny = clampf((by - static_cast<float>(work.top)) / static_cast<float>(std::max(1, work.height())), 0.f, 1.f);
            }
          } else if (dragKind_ == DragKind::Snowman) {
            for (auto& s : d.snowmen) {
              if (s.id != dragId_) continue;
              float hh = SnowmanHeightPx(s.scale, dpi);
              float bx = clampf(static_cast<float>(pt.x) - dragOffX_, static_cast<float>(work.left) + 0.3f * hh,
                                static_cast<float>(work.right) - 0.3f * hh);
              float by = clampf(static_cast<float>(pt.y) - dragOffY_, static_cast<float>(work.top) + hh,
                                static_cast<float>(work.bottom));
              s.free = true;
              s.monitor = Narrow(mi2.szDevice);
              s.nx = clampf((bx - static_cast<float>(work.left)) / static_cast<float>(std::max(1, work.width())), 0.f, 1.f);
              s.ny = clampf((by - static_cast<float>(work.top)) / static_cast<float>(std::max(1, work.height())), 0.f, 1.f);
            }
          } else if (dragKind_ == DragKind::Free) {
            for (auto& fr : d.free) {
              if (fr.id != dragId_) continue;
              float bx = clampf(static_cast<float>(pt.x) - dragOffX_, static_cast<float>(work.left) + 10.f * dpi,
                                static_cast<float>(work.right) - 10.f * dpi);
              float by = clampf(static_cast<float>(pt.y) - dragOffY_, static_cast<float>(work.top) + 10.f * dpi,
                                static_cast<float>(work.bottom) - 10.f * dpi);
              if (IsFrostSlot(fr.frostSlot)) { fr.frostMoved=true; fr.snowmanAttached=false; }
              fr.monitor = Narrow(mi2.szDevice);
              fr.nx = clampf((bx - static_cast<float>(work.left)) / static_cast<float>(std::max(1, work.width())), 0.01f, 0.99f);
              fr.ny = clampf((by - static_cast<float>(work.top)) / static_cast<float>(std::max(1, work.height())), 0.01f, 0.99f);
            }
          }
          PushDecor();
          return 0;
        }
        std::vector<DecorLayoutItem> layout;
        bool isTree = false;
        int hit = HitItem(pt, layout, isTree);
        uint32_t hov = hit >= 0 ? layout[static_cast<size_t>(hit)].id : 0;
        if (hov != hoverId_) {
          hoverId_ = hov;
          UpdateHoverPreview(hov);
          PushConfig();
        }
        return 0;
      }
      // WM_LBUTTONUP
      releasingCatcherCapture_=true;
      if(GetCapture()==h)ReleaseCapture();
      releasingCatcherCapture_=false;
      if (paletteDrag_) {
        paletteDrag_ = false;
        pressed_ = dragging_ = false;
        dragKind_ = DragKind::None;
        ScheduleSave();
        return 0;
      }
      if (swallowUp_) {
        swallowUp_ = false;
        pressed_ = dragging_ = false;
        dragKind_ = DragKind::None;
        return 0;
      }
      if(!pressed_)return 0; // a click routed away or cancelled cannot spawn an object on release
      bool wasDrag = dragging_;
      pressed_ = dragging_ = false;
      dragKind_ = DragKind::None;
      if (wasDrag) ScheduleSave();
      else if(engine_.DesktopPointCovered(pt)) {dragSelection_={};return 0;}
      else if (tool_ == Tool::Erase && dragSelection_.attachment != kWholeDecor) {
        if (ErasePlacedDecor(state_.decor, dragSelection_)) {
          decorSelection_ = {};
          hoverId_ = 0;
          PushDecor();
          PushConfig();
          ScheduleSave();
        }
      } else if (dragSelection_.attachment == kWholeDecor || tool_ == Tool::Hat || tool_ == Tool::Scarf) {
        DecorClick(pt);
      }
      dragSelection_ = {};
      return 0;
    }
    case WM_MOUSEWHEEL: {
      const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};  // screen coordinates for the wheel
      const HWND under=WindowFromPoint(pt);
      const bool foreign=under && std::find(catchers_.begin(),catchers_.end(),GetAncestor(under,GA_ROOT))==catchers_.end();
      if((engine_.DesktopPointCovered(pt) || foreign) && !dragging_ && !paletteDrag_) {
        // Windows may send wheel to the focused desktop editor even when the
        // cursor is over another app (inactive-window scrolling off).
        // The region hole names the actual recipient; do not resize decor.
        if(foreign)
          PostMessageW(under,WM_MOUSEWHEEL,w,l);
        return 0;
      }
      if (colorPopup_.open || paletteDrag_) return 0;
      DecorSelection target = dragging_ ? dragSelection_ : DecorSelection{};
      if (!target.id) {
        std::vector<DecorLayoutItem> layout;
        bool isTree = false;
        const int hit = HitItem(pt, layout, isTree);
        if (hit >= 0) target = DecorSelectionAt(layout[static_cast<size_t>(hit)], pt);
      }
      const float steps = static_cast<float>(GET_WHEEL_DELTA_WPARAM(w)) / static_cast<float>(WHEEL_DELTA);
      ResizeDecorSelection(target, steps);
      return 0;
    }
    case WM_CLOSE:
      ExitDecorate();
      return 0;
    default:
      return DefWindowProcW(h, m, w, l);
  }
}

// ------------------------------------------------------------ window procs

LRESULT CALLBACK App::ControlProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (g_app) return g_app->Handle(h, m, w, l);
  return DefWindowProcW(h, m, w, l);
}

LRESULT CALLBACK App::CatcherProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (g_app) return g_app->HandleCatcher(h, m, w, l);
  return DefWindowProcW(h, m, w, l);
}

LRESULT App::Handle(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (taskbarCreatedMsg_ && m == taskbarCreatedMsg_) {
    // Explorer restarted: re-add the tray icon, the taskbar window changed.
    Log("explorer restarted");
    AddTrayIcon();
    tracker_.RequestRescan();
    SetTimer(hwnd_, T_MONITORS, 500, nullptr);
    return 0;
  }
  switch (m) {
    case WM_APP_TRAY: {
      // NOTIFYICON_VERSION_4: NIN_SELECT (left click / Enter) and WM_CONTEXTMENU
      // (right click). A left click or double click opens the settings window;
      // the right-click menu keeps only the quick actions.
      UINT ev = LOWORD(l);
      if (ev == WM_CONTEXTMENU) {
        POINT pt{GET_X_LPARAM(w), GET_Y_LPARAM(w)};
        ShowMenu(pt);
      } else if (ev == NIN_SELECT || ev == NIN_KEYSELECT || ev == WM_LBUTTONDBLCLK) {
        if (!opts_.harness) settingsWnd_.Show();
      }
      return 0;
    }
    case WM_APP_SECOND_INSTANCE:
      // Started again (START.cmd twice, autostart + manual): show the settings.
      if (!opts_.harness) settingsWnd_.Show();
      return 0;
    case WM_APP_SCENE_MASK:
      if (decorate_) UpdateCatcherRegions();
      return 0;
    case WM_APP_FOREGROUND:
      if(decorate_)UpdateCatcherRegions(true);
      CheckFullscreen();
      SetTimer(hwnd_, T_TOPMOST, 150, nullptr);
      return 0;
    case WM_APP_FS_CHECK:
      // Refresh geometry immediately when a foreground app moves/maximizes.
      // This doesn't change or raise the snowfall overlay.
      if(decorate_)UpdateCatcherRegions(true);
      CheckFullscreen();
      return 0;
    case WM_APP_DECOR_UPDATE: {
      std::vector<SnowmanUpdate> ups;
      engine_.TakeSnowmanUpdates(ups);
      bool changed = false;
      // Balls stacked three high turn into a real snowman on that edge.
      std::vector<SnowballSnowmanSpawn> ballSpawns;
      engine_.TakeSnowballSpawns(ballSpawns);
      std::vector<SculptResolution> sculpted;
      for (const auto& sp : ballSpawns) {
        if (static_cast<int>(state_.decor.snowmen.size()) >= kMaxSnowmen) {
          sculpted.push_back({sp.token,0});continue; // explicitly retire rejected visual
        }
        const int color = state_.settings.decorColor >= 0 ? state_.settings.decorColor % kDecorColorCount : 0;
        SnowmanDecor s = MakeSnowmanFromBalls(state_.decor.nextId++, sp.scale, clampf(sp.relX, 0.f, 1.f),
                                              sp.fBottom, sp.fMiddle, sp.fTop, sp.layers, color, color);
        s.free = false;
        s.collectedSnow = sp.collectedSnow;
        s.sweptSnow = sp.sweptSnow;
        s.anchor.taskbar = sp.taskbar;
        s.anchor.hwnd = sp.surface;
        s.monitor=sp.monitor;
        sculpted.push_back({sp.token,s.id});
        state_.decor.snowmen.push_back(s);
        changed = true;
      }
      for (const auto& up:ups) changed=ApplySnowmanUpdate(state_.decor,up) || changed;
      // Publish the accepted IDs with this exact roster, so the render thread
      // can retire each pending tower in the same frame its snowman appears.
      if(changed || !sculpted.empty())engine_.SetDecor(state_.decor,sculpted);
      if(changed)ScheduleSave();
      return 0;
    }
    case WM_HOTKEY:
      if (w == HK_TOGGLE) OnCommand(ID_ENABLED);
      else if (w == HK_DECORATE) decorate_ ? ExitDecorate() : EnterDecorate();
      return 0;
    case WM_TIMER:
      switch (w) {
        case T_FAST_FS:
          QuickForegroundPause();
          break;
        case T_UPDATE_AUTO: {
          const auto now = GetTickCount64();
          const bool due = updateSchedule_.TakeDue(now);
          ArmAutomaticUpdateTimer(now);
          if (due) CheckUpdates(false);
          break;
        }
        case T_UPDATE_POLL: PollUpdate(); break;
        case T_FULLSCREEN:
          if (settingsWnd_.IsOpen()) SyncStartup();
          CheckFullscreen();
          if (DiagnosticsLogging())
            for (const std::string& line : DiagnosticsLines()) Log("diag: %s", line.c_str());
          break;
        case T_PAUSE_HOUR: SetPauseHour(false); break;
        case T_FS_DEBOUNCE:
          KillTimer(hwnd_, T_FS_DEBOUNCE);
          CheckFullscreen();
          break;
        case T_SAVE: SaveNow(); break;
        case T_MONITORS:
          KillTimer(hwnd_, T_MONITORS);
          engine_.Command(EngineCommand::MonitorsChanged);
          tracker_.RequestRescan();
          if (decorate_) {
            ExitDecorate();
          }
          break;
        case T_SLOW: {
          bool b = battery_, r = remote_, red = reduced_;
          float n = night_;
          RefreshSystemState();
          if (b != battery_ || r != remote_ || red != reduced_ || std::fabs(n - night_) > 0.01f) PushConfig();
          break;
        }
        case T_TOPMOST:
          // Snowfall/actors retain their existing overlay z-order. The
          // desktop palette's masked composition is unaffected by this.
          KillTimer(hwnd_, T_TOPMOST);
          engine_.Command(EngineCommand::ReassertTopmost);
          break;
        case T_FROST_NOW:
          KillTimer(hwnd_,T_FROST_NOW);
          SettingsAction(UiAction::FrostPreset);
          break;
        case T_TRAIN_NOW:
          KillTimer(hwnd_, T_TRAIN_NOW);
          engine_.Command(EngineCommand::Train);
          Log("debug: gift train requested (--train-now)");
          break;
        case T_QUIT_AFTER:
          DestroyWindow(hwnd_);
          break;
      }
      return 0;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
      SetTimer(hwnd_, T_MONITORS, 300, nullptr);
      return 0;
    case WM_SETTINGCHANGE:
      if (w == SPI_SETWORKAREA) SetTimer(hwnd_, T_MONITORS, 300, nullptr);
      if (w == SPI_SETCLIENTAREAANIMATION) {
        RefreshSystemState();
        PushConfig();
      }
      return 0;
    case WM_POWERBROADCAST:
      if (w == PBT_APMSUSPEND) {
        systemPaused_ = true;
        SaveNow();
        PushConfig();
      } else if (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND) {
        systemPaused_ = false;
        RefreshSystemState();
        PushConfig();
        SetTimer(hwnd_, T_MONITORS, 1000, nullptr);  // displays and GPU may have changed
      } else if (w == PBT_APMPOWERSTATUSCHANGE) {
        RefreshSystemState();
        PushConfig();
      } else if (w == PBT_POWERSETTINGCHANGE) {
        auto* ps = reinterpret_cast<POWERBROADCAST_SETTING*>(l);
        if (ps && IsEqualGUID(ps->PowerSetting, kDisplayState) && ps->DataLength >= sizeof(DWORD)) {
          displayOff_ = *reinterpret_cast<const DWORD*>(ps->Data) == 0;
        }
        RefreshSystemState();
        PushConfig();
      }
      return TRUE;
    case WM_WTSSESSION_CHANGE:
      if (w == WTS_SESSION_LOCK) systemPaused_ = true;
      else if (w == WTS_SESSION_UNLOCK) systemPaused_ = false;
      if (w == WTS_REMOTE_CONNECT || w == WTS_CONSOLE_CONNECT || w == WTS_REMOTE_DISCONNECT ||
          w == WTS_CONSOLE_DISCONNECT)
        SetTimer(hwnd_, T_MONITORS, 1000, nullptr);
      RefreshSystemState();
      PushConfig();
      return 0;
    case WM_QUERYENDSESSION:
      SaveNow();
      return TRUE;
    case WM_ENDSESSION:
      if (w) SaveNow();
      return 0;
    case WM_CLOSE:
      DestroyWindow(h);
      return 0;
    case WM_DESTROY:
      // Release everything tied to this window while it still exists.
      if (DiagnosticsLogging()) {
        std::string report = DiagnosticsReport();
        Log("diagnostics report at exit:");
        size_t start = 0;
        while (start < report.size()) {
          size_t end = report.find("\r\n", start);
          if (end == std::string::npos) end = report.size();
          Log("  %s", report.substr(start, end - start).c_str());
          start = end + 2;
        }
      }
      settingsWnd_.Destroy();
      KillTimer(h, T_FULLSCREEN);
      KillTimer(h, T_FS_DEBOUNCE);
      KillTimer(h, T_SLOW);
      KillTimer(h, T_PAUSE_HOUR);
      KillTimer(h, T_UPDATE_AUTO);
      KillTimer(h, T_UPDATE_POLL);
      for (HPOWERNOTIFY& pn : powerNotify_) {
        if (pn) UnregisterPowerSettingNotification(pn);
        pn = nullptr;
      }
      WTSUnRegisterSessionNotification(h);
      UnregisterHotkeys();
      RemoveTrayIcon();
      PostQuitMessage(0);
      return 0;
    default:
      return DefWindowProcW(h, m, w, l);
  }
}

// -------------------------------------------------------------------- run

int App::Run(const LaunchOptions& opts) {
  opts_ = opts;
  g_app = this;
  LogInit(opts_.instance, opts_.console, opts_.logPath);
  Log("launch: mode=%s interactive=%d updateRelaunch=%d", AppModeName(LaunchMode()), opts_.interactive ? 1 : 0,
      opts_.updateRelaunch ? 1 : 0);
  Log("Desktop Snow %s starting (instance %s, Windows build %lu, harness %d)", SNOW_BUILD_ID,
      Narrow(opts_.instance).c_str(), OsBuild(), opts_.harness);

  // Single instance per instance name. An updater-started successor must take
  // over: the previous process still holds the mutex while it shuts down, so
  // when the update signal is present, wait a couple of seconds for it.
  std::wstring mutexName = L"Local\\DesktopSnow." + opts_.instance;
  HANDLE mutex = CreateMutexW(nullptr, TRUE, mutexName.c_str());
  std::wstring ctlClass = L"DesktopSnowControl." + opts_.instance;
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    const HANDLE takeover = OpenEventW(SYNCHRONIZE, FALSE, L"Local\\DesktopSnow.Updating");
    bool acquired = false;
    if (takeover || opts_.updateRelaunch) {
      Log("update handover: waiting for the previous instance to release the mutex");
      for (int attempt = 0; attempt < 30; ++attempt) {
        if (mutex) CloseHandle(mutex);
        Sleep(100);
        mutex = CreateMutexW(nullptr, TRUE, mutexName.c_str());
        if (GetLastError() != ERROR_ALREADY_EXISTS) {
          acquired = true;
          break;
        }
      }
      Log(acquired ? "update handover: the new instance is taking over" : "update handover: the mutex stayed busy");
      if (takeover) CloseHandle(takeover);
    }
    if (!acquired) {
      HWND other = FindWindowW(ctlClass.c_str(), nullptr);
      if (other) PostMessageW(other, WM_APP_SECOND_INSTANCE, 0, 0);
      Log("another instance is running; exiting");
      if (mutex) CloseHandle(mutex);
      return 0;
    }
  }

  // Local CI entry point: exercise the same Setup handoff with the main mutex
  // held, without depending on a published release or a network download.
  if (!opts_.applySetup.empty()) {
    int code = 0;
    try {
      snow::win::LaunchSetupUpdate(std::filesystem::absolute(opts_.applySetup));
    } catch (const std::exception& e) {
      Log("update: Setup handoff failed: %s", e.what());
      code = 2;
    }
    if (mutex) CloseHandle(mutex);
    return code;
  }

  HINSTANCE hinst = GetModuleHandleW(nullptr);
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = ControlProc;
  wc.hInstance = hinst;
  wc.lpszClassName = ctlClass.c_str();
  RegisterClassExW(&wc);
  WNDCLASSEXW cc{};
  cc.cbSize = sizeof(cc);
  cc.lpfnWndProc = CatcherProc;
  cc.hInstance = hinst;
  std::wstring catcherClass = L"DesktopSnowDecorate." + opts_.instance;
  cc.lpszClassName = catcherClass.c_str();
  cc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
  RegisterClassExW(&cc);

  // A hidden top-level window (not message-only) so that broadcasts such as
  // WM_DISPLAYCHANGE, WM_SETTINGCHANGE and TaskbarCreated reach us.
  hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, ctlClass.c_str(), L"Desktop Snow", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                          hinst, nullptr);
  taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");
  ChangeWindowMessageFilterEx(hwnd_, taskbarCreatedMsg_, MSGFLT_ALLOW, nullptr);

  LoadState();
  if (opts_.noPause) {
    state_.settings.pauseFullscreen = false;
    state_.settings.pauseMaximized = false;
  }
  RefreshSystemState();
  if (!opts_.harness) InitSettingsWindow();
  tracker_.Start(hwnd_, opts_.harness);
  engine_.Start(opts_, &tracker_, hwnd_);
  PushConfig();
  PushDecor();
  AddTrayIcon();
  RegisterHotkeys();
  WTSRegisterSessionNotification(hwnd_, NOTIFY_FOR_THIS_SESSION);
  powerNotify_[0] = RegisterPowerSettingNotification(hwnd_, &kPowerSaving, DEVICE_NOTIFY_WINDOW_HANDLE);
  powerNotify_[1] = RegisterPowerSettingNotification(hwnd_, &kAcDc, DEVICE_NOTIFY_WINDOW_HANDLE);
  powerNotify_[2] = RegisterPowerSettingNotification(hwnd_, &kDisplayState, DEVICE_NOTIFY_WINDOW_HANDLE);
  // Fullscreen: WinEvents (foreground, foreground moved/resized, windows shown,
  // hidden, closed) trigger a check; this timer is the fallback.
  CheckFullscreen(true);
  SyncAutomaticUpdateTimer();
  SetTimer(hwnd_, T_FULLSCREEN, 500, nullptr);
  SetTimer(hwnd_, T_FAST_FS, 45, nullptr);
  SetTimer(hwnd_, T_SLOW, 30000, nullptr);
  if (opts_.frostNow) SetTimer(hwnd_,T_FROST_NOW,750,nullptr);
  if (opts_.trainNow) SetTimer(hwnd_, T_TRAIN_NOW, 2000, nullptr);
  if (!opts_.harness && !opts_.noPersist && state_.decor.trees.empty() && state_.decor.snowmen.empty() &&
      !store_->file().empty()) {
    // First run: nothing to configure, just a hint where the menu lives.
    std::error_code ec;
    if (!std::filesystem::exists(store_->file(), ec)) Balloon(std::string(T(Str::Tagline)) + " " + T(Str::TipDecorateHint));
  }
  wchar_t qa[16] = {};
  int quitAfter = opts_.quitAfter;
  if (quitAfter <= 0 && GetEnvironmentVariableW(L"DESKTOPSNOW_QUIT_AFTER", qa, 16) > 0) quitAfter = _wtoi(qa);
  if (quitAfter > 0) SetTimer(hwnd_, T_QUIT_AFTER, static_cast<UINT>(quitAfter) * 1000, nullptr);
  if (DiagnosticsLogging()) Log("diagnostics: logging every pause decision every 0.5 s");

  std::wstring quitName = L"Local\\DesktopSnow." + opts_.instance + L".Quit";
  quitEvent_ = CreateEventW(nullptr, TRUE, FALSE, quitName.c_str());

  MSG msg;
  bool running = true;
  while (running) {
    DWORD rc = MsgWaitForMultipleObjectsEx(quitEvent_ ? 1 : 0, &quitEvent_, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    if (quitEvent_ && rc == WAIT_OBJECT_0) {
      Log("quit event signalled");
      DestroyWindow(hwnd_);
      ResetEvent(quitEvent_);
    }
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) {
        running = false;
        break;
      }
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }

  Log("shutting down");
  // A normal quit during a confirmed download must not leave an installer
  // behind or restart an application the user has just closed.
  if (staging_.valid()) {
    try {
      const auto stage = staging_.get();
      std::error_code ignored;
      std::filesystem::remove_all(stage, ignored);
    } catch (const std::exception& e) {
      Log("update cancelled: %s", e.what());
    }
  }
  ExitDecorate();
  SaveNow();
  engine_.Stop();
  tracker_.Stop();
  if (icon_) DestroyIcon(icon_);
  if (quitEvent_) CloseHandle(quitEvent_);
  if (mutex) {
    ReleaseMutex(mutex);
    CloseHandle(mutex);
  }
  g_app = nullptr;
  Log("bye");
  return 0;
}

}  // namespace snow::win
