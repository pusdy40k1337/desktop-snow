// Desktop Snow - entry point.
#include "app.h"
#include "../core/updates.h"
#include "platform.h"
#include "settings_window.h"
#include "snapshot.h"
#include "snapshot_yeti.h"
#include "updater.h"

#ifndef SNOW_BUILD_ID
#define SNOW_BUILD_ID "dev"
#endif

#include <shellapi.h>
#include <dbghelp.h>
#include <objbase.h>

#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <string>

namespace {

std::wstring g_dumpDir;

// A single-exe update swaps the running file through DesktopSnow.exe.old; if the
// process was killed in the middle, the leftover is deleted on the next start.
void CleanUpAfterSingleExeUpdate() {
  const std::wstring exe = snow::win::ExePath();
  if (exe.empty()) return;
  const std::wstring old = snow::StaleOldPathW(exe, true);  // <exe>.old
  if (old.empty() || GetFileAttributesW(old.c_str()) == INVALID_FILE_ATTRIBUTES) return;
  // The previous image stays mapped until its process fully exits: retry.
  for (int attempt = 0; attempt < 6; ++attempt) {
    if (DeleteFileW(old.c_str())) return;
    if (GetFileAttributesW(old.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    Sleep(300);
  }
}

LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep) {
  // Best effort minidump. WinEvent hooks, hotkeys and the tray icon are owned by
  // the process and are released by the OS when it terminates.
  std::wstring path = g_dumpDir + L"\\crash.dmp";
  HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f != INVALID_HANDLE_VALUE) {
    MINIDUMP_EXCEPTION_INFORMATION mei{};
    mei.ThreadId = GetCurrentThreadId();
    mei.ExceptionPointers = ep;
    mei.ClientPointers = FALSE;
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f, MiniDumpNormal, &mei, nullptr, nullptr);
    CloseHandle(f);
  }
  snow::win::Log("CRASH: exception 0x%08lx, dump written to logs\\crash.dmp",
                 ep && ep->ExceptionRecord ? static_cast<unsigned long>(ep->ExceptionRecord->ExceptionCode) : 0ul);
  return EXCEPTION_CONTINUE_SEARCH;
}

void EnablePerMonitorV2() {
  // The manifest already declares PerMonitorV2; this is a fallback for odd launchers.
  using Fn = BOOL(WINAPI*)(HANDLE);
  HMODULE user32 = GetModuleHandleW(L"user32.dll");
  auto fn = user32 ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")))
                   : nullptr;
  if (fn) fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4)));  // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
}

void PrintUsage() {
  std::printf(
      "DesktopSnow.exe [options]\n"
      "  --debug              debug overlay (tracked rects, cadence, canvas count)\n"
      "  --console            log to a console window as well as the log file\n"
      "  --sync latch|vsync   frame pacing mode (default: settings, latch)\n"
      "  --telemetry <csv>    per-frame log of window and canvas positions\n"
      "  --log <file>         append the log to this file (default: %%LOCALAPPDATA%%\\DesktopSnow\\logs)\n"
      "  --instance <name>    run a separate instance (own state file and mutex)\n"
      "  --no-persist         do not write the state file\n"
      "  --harness            measurement mode used by SnowHarness.exe\n"
      "  --diagnostics        log the pause decision of every monitor every 0.5 s\n"
      "  --train-now          send the gift train once, about two seconds after start\n"
      "  --quit-after <s>     exit after <s> seconds\n"
      "  --render-toolbar <dir>  write native toolbar snapshots, each selection at 100/125/150%% DPI\n"
      "  --render-yeti <dir>  render the complete native yeti visit at three DPI scales\n"
      "  --render-frost <dir> [--frost-dpi 100|125|150] eight transparent native frames\n"
      "  --frost-now             launch the live V9 preset without saving settings\n"
      "  --render-decor <dir> render every decoration and visitor with Direct2D into\n"
      "                       <dir>\\decor-<theme>.png and exit\n"
      "  --render-settings <dir>  render every settings page into <dir>\\settings-*.png and exit\n");
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  EnablePerMonitorV2();
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argc > 1 && std::wstring_view(argv[1]) == L"--validate-portable-zip") {
    const std::wstring zip = argc == 3 ? argv[2] : L"";
    LocalFree(argv);
    std::string error = "Missing portable ZIP path";
    if (!zip.empty() && snow::win::ValidatePortableZip(zip, error)) return 0;
    OutputDebugStringA(error.c_str());
    return 2;
  }
  CleanUpAfterSingleExeUpdate();

  snow::win::LaunchOptions opts;
  wchar_t ci[16]{};
  opts.interactive = argc > 0 && !GetEnvironmentVariableW(L"CI", ci, 16) &&
                     !GetEnvironmentVariableW(L"GITHUB_ACTIONS", ci, 16);
  const auto mode = snow::win::LaunchMode();
  float frostDpi=0.f;
  bool help = false, renderToolbar=false;
  std::wstring renderDecorDir, renderSettingsDir, renderYetiDir;
  for (int i = 1; i < argc; ++i) {
    std::wstring a = argv[i];
    opts.interactive = opts.interactive && snow::InteractiveOption(mode, a);
    auto next = [&]() -> std::wstring { return i + 1 < argc ? std::wstring(argv[++i]) : std::wstring(); };
    if (a == L"--apply-setup") opts.applySetup = next();
    if (a == L"--update-relaunch") opts.updateRelaunch = true;
    else if (a == L"--debug") opts.debug = true;
    else if (a == L"--render-yeti") renderYetiDir = next();
    else if (a == L"--render-toolbar") { renderDecorDir=next(); renderToolbar=true; }
    else if (a == L"--render-frost") { renderDecorDir=next(); frostDpi=1.f; }
    else if (a == L"--frost-dpi") { auto s=next(); frostDpi=(s==L"150"?1.5f:(s==L"125"?1.25f:1.f)); }
    else if (a == L"--frost-now") { opts.frostNow=true; opts.noPersist=true; }
    else if (a == L"--render-decor") renderDecorDir = next();
    else if (a == L"--render-settings") renderSettingsDir = next();
    else if (a == L"--diagnostics") opts.diagnostics = true;
    else if (a == L"--train-now") opts.trainNow = true;
    else if (a == L"--quit-after") opts.quitAfter = _wtoi(next().c_str());
    else if (a == L"--console") opts.console = true;
    else if (a == L"--harness") {
      opts.harness = true;
      opts.noPersist = true;
    } else if (a == L"--no-persist") opts.noPersist = true;
    else if (a == L"--no-pause") opts.noPause = true;
    else if (a == L"--instance") opts.instance = next();
    else if (a == L"--telemetry") opts.telemetryPath = next();
    else if (a == L"--trace-frames") opts.frameTracePath = next();
    else if (a == L"--log") opts.logPath = next();
    else if (a == L"--sync") opts.syncOverride = snow::win::Narrow(next());
    else if (a == L"--predict" || a == L"--predictor") next();  // legacy harness arguments
    else if (a == L"--latch-margin") opts.latchMarginOverride = static_cast<float>(_wtof(next().c_str()));
    else if (a == L"--help" || a == L"-h" || a == L"/?") help = true;
  }
  if (argv) LocalFree(argv);
  if (opts.instance.empty()) opts.instance = L"main";
  for (wchar_t& ch : opts.instance)
    if (!iswalnum(ch) && ch != L'-' && ch != L'_') ch = L'_';
  if (opts.syncOverride != "latch" && opts.syncOverride != "vsync") opts.syncOverride.clear();

  if (!renderYetiDir.empty()) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int rc = snow::win::RenderYetiSnapshots(renderYetiDir);
    CoUninitialize();
    return rc;
  }
  if (!renderDecorDir.empty() || !renderSettingsDir.empty()) opts.console = true;
  if (opts.console || help) {
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) AllocConsole();
    FILE* f = nullptr;
    freopen_s(&f, "CONOUT$", "w", stdout);
    opts.console = true;
  }
  if (help) {
    PrintUsage();
    return 0;
  }
  if (!renderDecorDir.empty() || !renderSettingsDir.empty()) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int rc = !renderDecorDir.empty() ? snow::win::RenderDecorSnapshots(renderDecorDir, SNOW_BUILD_ID, frostDpi, renderToolbar)
                                     : snow::win::RenderSettingsSnapshots(renderSettingsDir, SNOW_BUILD_ID);
    std::fflush(stdout);
    CoUninitialize();
    return rc;
  }
  g_dumpDir = snow::win::LogDir();
  SetUnhandledExceptionFilter(CrashFilter);
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  int rc;
  {
    snow::win::App app;
    rc = app.Run(opts);
  }
  CoUninitialize();
  return rc;
}
