#include "updater.h"
#include "platform.h"
#include "../core/json.h"
#include "../core/sha256.h"

#include <winhttp.h>
#include <objbase.h>
#include <algorithm>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <vector>

#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4  // Windows 8.1+; keep old MinGW compiling.
#endif

namespace snow::win {
namespace {
namespace fs = std::filesystem;
using Internet = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;

void Require(bool ok, const std::string& why) {
  if (!ok) throw std::runtime_error(why);
}

// GitHub answers 403 to requests without a User-Agent; WinHTTP sends none by
// default, so every request names the app with its version explicitly. No
// Authorization header is sent anywhere: a stale or empty token is exactly what
// turns update checks into HTTP 403s on shared/VPN addresses.
const std::wstring& Agent() {
  static const std::wstring agent = Widen("DesktopSnow/" SNOW_VERSION);
  return agent;
}

Internet OpenSession() {
  Internet session(WinHttpOpen(Agent().c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                               WINHTTP_NO_PROXY_BYPASS, 0),
                   WinHttpCloseHandle);
  // AUTOMATIC_PROXY needs Windows 8.1+; fall back to the legacy default proxy.
  if (!session)
    session.reset(WinHttpOpen(Agent().c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0));
  return session;
}

// A non-200 answer with its status, so the caller can tell a rate limit apart
// from a real failure and fall back to the release feed.
struct HttpError : std::runtime_error {
  explicit HttpError(std::string what, int code) : std::runtime_error(std::move(what)), status(code) {}
  int status;
};

std::string Fetch(const wchar_t* host, const std::wstring& path, size_t limit, UpdateStage stage,
                  bool allowMissing = false) {
  Internet session = OpenSession();
  Require(!!session && WinHttpSetTimeouts(session.get(), 8000, 10000, 15000, 30000),
          UpdateErrorText(stage, "WinHTTP session"));
  Internet connection(WinHttpConnect(session.get(), host, INTERNET_DEFAULT_HTTPS_PORT, 0), WinHttpCloseHandle);
  Require(!!connection, UpdateErrorText(stage, "cannot connect to " + Narrow(host)));
  Internet request(WinHttpOpenRequest(connection.get(), L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE),
                   WinHttpCloseHandle);
  DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;  // github.com -> objects.githubusercontent.com
  Require(request && WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy)),
          UpdateErrorText(stage, "redirect policy"));
  const std::wstring headers = L"User-Agent: " + Agent() +
                               L"\r\nAccept: application/vnd.github+json"
                               L"\r\nX-GitHub-Api-Version: 2022-11-28";
  Require(WinHttpAddRequestHeaders(request.get(), headers.c_str(), static_cast<DWORD>(-1),
                                   WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE),
          UpdateErrorText(stage, "request headers"));
  Require(WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
          WinHttpReceiveResponse(request.get(), nullptr), UpdateErrorText(stage, "network request"));
  DWORD status = 0, size = sizeof(status);
  Require(WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                              nullptr, &status, &size, nullptr) != FALSE, UpdateErrorText(stage, "HTTP status"));
  if (allowMissing && status == 404) return {};
  if (status != 200) throw HttpError(UpdateErrorText(stage, "HTTP " + std::to_string(status)),
                                     static_cast<int>(status));
  std::string bytes;
  char buffer[32768];
  for (;;) {
    DWORD n = 0;
    Require(WinHttpReadData(request.get(), buffer, sizeof(buffer), &n) != FALSE,
            UpdateErrorText(stage, "download interrupted"));
    if (!n) break;
    Require(bytes.size() + n <= limit, UpdateErrorText(stage, "response too large"));
    bytes.append(buffer, n);
  }
  return bytes;
}

fs::path SystemTool(const wchar_t* name) {
  wchar_t dir[MAX_PATH]{};
  const auto n = GetSystemDirectoryW(dir, MAX_PATH);
  Require(n && n < MAX_PATH, UpdateErrorText(UpdateStage::Install, "Windows system directory"));
  return fs::path(dir) / name;
}

std::string Tail(const fs::path& log) {
  std::ifstream in(log, std::ios::binary);
  if (!in) return {};
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  in.close();
  std::replace(text.begin(), text.end(), '\r', ' ');
  std::replace(text.begin(), text.end(), '\n', ' ');
  while (!text.empty() && text.back() == ' ') text.pop_back();
  if (text.size() > 300) text = text.substr(text.size() - 300);
  return text;
}

// Runs a system tool. With `wait` the helper's stdout/stderr go to `log`, so a
// failed verification or extraction can name its own reason in the dialog.
void Run(const fs::path& exe, std::wstring args, const fs::path& cwd, bool wait, UpdateStage stage,
         const fs::path& log = {}) {
  std::wstring cmd = L"\"" + exe.wstring() + L"\" " + args;
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  HANDLE out = INVALID_HANDLE_VALUE;
  SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
  if (wait && !log.empty()) {
    out = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS,
                      FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out != INVALID_HANDLE_VALUE) {
      si.dwFlags |= STARTF_USESTDHANDLES;
      si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
      si.hStdOutput = out;
      si.hStdError = out;
    }
  }
  PROCESS_INFORMATION pi{};
  // Always hidden: an updater must never flash a console window on the desktop.
  const DWORD flags = wait ? CREATE_NO_WINDOW : CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP;
  const BOOL started = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr,
                                      out != INVALID_HANDLE_VALUE, flags, nullptr, cwd.c_str(), &si, &pi);
  if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
  Require(started != FALSE, UpdateErrorText(stage, "cannot start update helper"));
  CloseHandle(pi.hThread);
  DWORD code = 0;
  if (wait) {
    if (WaitForSingleObject(pi.hProcess, 120000) != WAIT_OBJECT_0) {
      TerminateProcess(pi.hProcess, 1);
      WaitForSingleObject(pi.hProcess, 5000);
    }
    if (!GetExitCodeProcess(pi.hProcess, &code)) code = 1;
  }
  CloseHandle(pi.hProcess);
  if (code != 0) {
    std::string why = wait && !log.empty() ? Tail(log) : std::string();
    throw std::runtime_error(UpdateErrorText(stage, why.empty() ? "helper exited with code " + std::to_string(code)
                                                                : why));
  }
}

void Write(const fs::path& file, const std::string& bytes, UpdateStage stage) {
  std::ofstream out;
  out.exceptions(std::ios::failbit | std::ios::badbit);
  try {
    out.open(file, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
  } catch (const std::exception&) {
    throw std::runtime_error(UpdateErrorText(stage, "cannot write " + Narrow(file.wstring())));
  }
}

// PowerShell receives only fixed code. Paths (including %, &, spaces and
// Unicode), the expected hash and PID travel as JSON, never as shell syntax.
std::string OneLine(std::string script) {
  std::replace(script.begin(), script.end(), '\n', ' ');
  return script;
}

constexpr char prepare[] = R"PS(
$ErrorActionPreference='Stop';
$logDir=$env:DSNOW_LOG_DIR;
if ($logDir) {[void][IO.Directory]::CreateDirectory($logDir); $log=Join-Path $logDir 'updater.log'} else {$log=$null};
function Step([string]$m) { if ($log) {Add-Content -LiteralPath $log -Value ((Get-Date).ToString('yyyy-MM-dd HH:mm:ss')+' '+$m)} };
Step 'prepare: verifying the archive';
$c=Get-Content -LiteralPath .\update.json -Raw -Encoding UTF8 | ConvertFrom-Json;
$stream=[IO.File]::OpenRead((Join-Path $PWD 'package.zip'));
$sha=[Security.Cryptography.SHA256]::Create();
try {$hash=[BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-','')} finally {$stream.Dispose(); $sha.Dispose()};
if ($c.hash -and $hash -ne $c.hash) {throw ('Checksum mismatch: expected '+$c.hash+', got '+$hash)};
Add-Type -AssemblyName System.IO.Compression.FileSystem;
$zip=[IO.Compression.ZipFile]::OpenRead((Join-Path $PWD 'package.zip'));
try {
  $seen=@{}; $total=0;
  foreach ($e in $zip.Entries) {
    if ($c.files -notcontains $e.FullName -or $seen.ContainsKey($e.FullName)) {throw 'Unexpected ZIP entry'} ;
    if ((($e.ExternalAttributes -shr 16) -band 61440) -eq 40960) {throw 'ZIP link rejected'} ;
    $seen[$e.FullName]=$true; $total+=$e.Length;
    if ($total -gt 268435456) {throw 'Archive too large'}
  };
  if (!$seen.ContainsKey('DesktopSnow.exe')) {throw 'Missing application'}
} finally { $zip.Dispose() };
Step 'prepare: extracting the archive';
[void][IO.Directory]::CreateDirectory((Join-Path $PWD 'new'));
& (Join-Path ([Environment]::SystemDirectory) 'tar.exe') -xf package.zip -C new;
if ($LASTEXITCODE -ne 0) {throw 'Extraction failed'} ;
$exe=Join-Path $PWD 'new\DesktopSnow.exe';
if ([Diagnostics.FileVersionInfo]::GetVersionInfo($exe).ProductName -ne 'Desktop Snow') {throw 'Wrong executable'} ;
$probe=Join-Path $c.dest ([IO.Path]::GetRandomFileName());
[IO.File]::Create($probe).Dispose(); [IO.File]::Delete($probe);
Step 'prepare: done, the archive is verified and extracted';
)PS";

constexpr char installPortable[] = R"PS(
$ErrorActionPreference='Stop'; $changed=@(); $stopped=$false;
$logDir=$env:DSNOW_LOG_DIR;
if ($logDir) {[void][IO.Directory]::CreateDirectory($logDir); $log=Join-Path $logDir 'updater.log'} else {$log=$null};
function Step([string]$m) {
  $line=(Get-Date).ToString('yyyy-MM-dd HH:mm:ss')+' '+$m;
  if ($log) {Add-Content -LiteralPath $log -Value $line};
  try { $tmpLog=Join-Path (Join-Path $env:TEMP 'DesktopSnowUpdate') 'update.log';
        [void][IO.Directory]::CreateDirectory((Split-Path $tmpLog));
        Add-Content -LiteralPath $tmpLog -Value $line } catch {};
};
try {
  Step 'portable: reading the update plan';
  $c=Get-Content -LiteralPath .\update.json -Raw -Encoding UTF8 | ConvertFrom-Json;
  Step ('portable: waiting for the app process '+$c.pid+' to exit');
  $old=Get-Process -Id $c.pid -ErrorAction SilentlyContinue;
  if ($old -and !$old.WaitForExit(60000)) {throw 'Desktop Snow did not exit'} ;
  $stopped=$true;
  Step 'portable: the app exited, swapping the exe through .old';
  $dst=Join-Path $c.dest 'DesktopSnow.exe';
  $bak=Join-Path $c.dest 'DesktopSnow.exe.old';
  if ([IO.File]::Exists($bak)) {[IO.File]::Delete($bak)} ;
  if ([IO.File]::Exists($dst)) {[IO.File]::Move($dst,$bak)} ;
  try {
    foreach ($name in $c.files) {
      $src=Join-Path $PWD ('new\'+$name);
      if (![IO.File]::Exists($src)) {continue} ;
      $target=Join-Path $c.dest $name;
      $done=$false;
      for ($try=1; $try -le 20 -and !$done; ++$try) {
        try { [IO.File]::Copy($src,$target,$true); $done=$true }
        catch { Step ('portable: copy retry '+$try+' for '+$name+' ('+$_.Exception.Message+')'); Start-Sleep -Milliseconds 250 }
      };
      if (!$done) {throw ('Cannot write '+$name)};
      Step ('portable: wrote '+$target);
      $changed+=$name
    };
    if (![IO.File]::Exists($dst)) {throw 'Missing application'} ;
    if ([Diagnostics.FileVersionInfo]::GetVersionInfo($dst).ProductName -ne 'Desktop Snow') {throw 'Wrong executable'} ;
    $wantVersion=[Diagnostics.FileVersionInfo]::GetVersionInfo((Join-Path $PWD 'new\DesktopSnow.exe')).FileVersion;
    $haveVersion=[Diagnostics.FileVersionInfo]::GetVersionInfo($dst).FileVersion;
    if ($wantVersion -ne $haveVersion) {throw ('The exe was not replaced: '+$haveVersion+' instead of '+$wantVersion)} ;
    Step ('portable: the exe is now '+$haveVersion)
  } catch {
    Step ('portable: failed ('+$_.Exception.Message+'), restoring the previous exe');
    if ([IO.File]::Exists($dst)) {[IO.File]::Delete($dst)} ;
    if ([IO.File]::Exists($bak)) {[IO.File]::Move($bak,$dst)} ;
    throw
  };
  Step 'portable: starting the new version';
  Start-Process -FilePath $dst -WorkingDirectory $c.dest;
  if ([IO.File]::Exists($bak)) {[IO.File]::Delete($bak)} ;
  Step 'portable: done';
  exit 0
} catch {
  Step ('portable: update failed: '+$_.Exception.Message);
  Add-Type -AssemblyName System.Windows.Forms;
  [Windows.Forms.MessageBox]::Show(('Update failed. '+$_.Exception.Message+' Backup folder: '+$PWD),'Desktop Snow');
  exit 1
}
)PS";

constexpr char prepareZipToExe[] = R"PS(
$ErrorActionPreference='Stop';
$c=Get-Content -LiteralPath .\update.json -Raw -Encoding UTF8 | ConvertFrom-Json;
$stream=[IO.File]::OpenRead((Join-Path $PWD 'package.zip'));
$sha=[Security.Cryptography.SHA256]::Create();
try {$hash=[BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-','')} finally {$stream.Dispose(); $sha.Dispose()};
if ($c.hash -and $hash -ne $c.hash) {throw ('Checksum mismatch: expected '+$c.hash+', got '+$hash)} ;
Add-Type -AssemblyName System.IO.Compression.FileSystem;
$zip=[IO.Compression.ZipFile]::OpenRead((Join-Path $PWD 'package.zip'));
try {
  $seen=@{}; $total=0;
  foreach ($e in $zip.Entries) {
    if ($c.files -notcontains $e.FullName -or $seen.ContainsKey($e.FullName)) {throw 'Unexpected ZIP entry'} ;
    if ((($e.ExternalAttributes -shr 16) -band 61440) -eq 40960) {throw 'ZIP link rejected'} ;
    $seen[$e.FullName]=$true; $total+=$e.Length;
    if ($total -gt 268435456) {throw 'Archive too large'}
  };
  if (!$seen.ContainsKey('DesktopSnow.exe')) {throw 'Missing application'}
} finally { $zip.Dispose() };
[void][IO.Directory]::CreateDirectory((Join-Path $PWD 'new'));
& (Join-Path ([Environment]::SystemDirectory) 'tar.exe') -xf package.zip -C new;
if ($LASTEXITCODE -ne 0) {throw 'Extraction failed'} ;
Move-Item -LiteralPath (Join-Path $PWD 'new\DesktopSnow.exe') -Destination (Join-Path $PWD 'package.exe') -Force;
Remove-Item -LiteralPath (Join-Path $PWD 'package.zip') -Force -ErrorAction SilentlyContinue;
Remove-Item -LiteralPath (Join-Path $PWD 'new') -Recurse -Force -ErrorAction SilentlyContinue;
if ([Diagnostics.FileVersionInfo]::GetVersionInfo((Join-Path $PWD 'package.exe')).ProductName -ne 'Desktop Snow') {throw 'Wrong executable'} ;
)PS";

constexpr char install[] = R"PS(
$ErrorActionPreference='Stop'; $changed=@(); $stopped=$false;
try {
  $c=Get-Content -LiteralPath .\update.json -Raw -Encoding UTF8 | ConvertFrom-Json;
  $old=Get-Process -Id $c.pid -ErrorAction SilentlyContinue;
  if ($old -and !$old.WaitForExit(60000)) {throw 'Desktop Snow did not exit'} ;
  $stopped=$true;
  $backup=[IO.Directory]::CreateDirectory((Join-Path $PWD 'backup')).FullName;
  foreach ($name in $c.files) {
    $src=Join-Path $PWD ('new\'+$name);
    if (![IO.File]::Exists($src)) {continue} ;
    $dst=Join-Path $c.dest $name;
    $bak=Join-Path $backup $name;
    if ([IO.File]::Exists($dst)) {[IO.File]::Copy($dst,$bak)} ;
    $changed+=$name;
    [IO.File]::Copy($src,$dst,$true)
  };
  Start-Process -FilePath (Join-Path $c.dest 'DesktopSnow.exe') -WorkingDirectory $c.dest;
  exit 0
} catch {
  $reason=$_.Exception.Message;
  foreach ($name in $changed) {
    $dst=Join-Path $c.dest $name; $bak=Join-Path $backup $name;
    try { if ([IO.File]::Exists($bak)) {[IO.File]::Copy($bak,$dst,$true)} else {[IO.File]::Delete($dst)} }
    catch { $reason+=' Rollback incomplete.' }
  };
  if ($stopped) { Start-Process -FilePath $c.original -WorkingDirectory $c.dest -ErrorAction SilentlyContinue };
  Add-Type -AssemblyName System.Windows.Forms;
  [Windows.Forms.MessageBox]::Show(('Update failed. '+$reason+' Backup folder: '+$PWD),'Desktop Snow');
  exit 1
}
)PS";
}  // namespace

// The releases.atom feed needs no API quota: on a 403/429 rate limit the
// newest entry still names its tag, and the ZIP URL follows our asset naming.
Release CheckFeed() {
  const std::string xml =
      Fetch(L"github.com", L"/pusdy40k1337/desktop-snow/releases.atom", 1024 * 1024, UpdateStage::Check);
  AtomRelease atom;
  Require(ParseAtomLatest(xml, &atom), UpdateErrorText(UpdateStage::Check, "release feed named no version"));
  Release r;
  r.tag = atom.tag;
  r.published = atom.published;
  // The feed names no assets: the archive URL is the convention, and the bare
  // exe can always be taken out of it. The setup installer is unknown offline,
  // so it is not promised here.
  r.zipUrl = AssetUrlForTag(atom.tag, false);
  r.url = r.zipUrl;
  // The feed carries no digest: the checksum step is skipped, extraction and the
  // file whitelist still guard the install.
  return r;
}

Release CheckReleases() {
  constexpr auto api = L"api.github.com";
  const std::wstring base = L"/repos/pusdy40k1337/desktop-snow/releases";
  constexpr size_t limit = 4 * 1024 * 1024;
  // /latest answers 404 whenever every release is a preview, so the list is
  // always fetched and the newest release with a Windows .zip asset wins.
  std::optional<Release> best;
  try {
    best = PickRelease(Fetch(api, base + L"/latest", limit, UpdateStage::Check, true),
                       Fetch(api, base + L"?per_page=10", limit, UpdateStage::Check));
  } catch (const HttpError& apiError) {
    if (!UpdateRateLimited(apiError.status)) throw;
    // The per-IP quota is gone (VPN or shared address): the web feed still works.
    try {
      return CheckFeed();
    } catch (const std::exception& feedError) {
      throw std::runtime_error(UpdateErrorText(
          UpdateStage::Check, "GitHub API is rate limited (HTTP " + std::to_string(apiError.status) +
                                  ") and the release feed failed too: " + feedError.what()));
    }
  }
  if (best.has_value()) return *best;
  // No usable asset through the API: the feed names the newest tag regardless.
  return CheckFeed();
}

// Tells a successor instance that this is an update handover, not a second
// launch: it waits for the dying process instead of bowing out to the mutex.
void SignalUpdateTakeover() {
  static HANDLE updating = CreateEventW(nullptr, TRUE, FALSE, L"Local\\DesktopSnow.Updating");
  if (updating) SetEvent(updating);
}

// Starts a detached, hidden child from its own folder; the caller exits.
void RunDetached(const fs::path& exe, const std::wstring& args, UpdateStage stage) {
  std::wstring cmd = L"\"" + exe.wstring() + L"\"";
  if (!args.empty()) cmd += L" " + args;
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi{};
  const BOOL started = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                                      DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr,
                                      exe.parent_path().c_str(), &si, &pi);
  Require(started != FALSE, UpdateErrorText(stage, "cannot start the updater (error " +
                                                       std::to_string(GetLastError()) + ")"));
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
}

// True when the file's version resource says it is Desktop Snow (the same
// check the installer used to make in PowerShell), so a swapped file can never
// be some random download.
bool IsDesktopSnowExe(const fs::path& file) {
  DWORD size = GetFileVersionInfoSizeW(file.c_str(), nullptr);
  if (!size) return false;
  std::vector<unsigned char> buffer(size);
  if (!GetFileVersionInfoW(file.c_str(), 0, size, buffer.data())) return false;
  struct LangAndCodePage {
    WORD language, codePage;
  };
  LangAndCodePage* translation = nullptr;
  UINT len = 0;
  if (!VerQueryValueW(buffer.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&translation), &len) ||
      len < sizeof(LangAndCodePage))
    return false;
  wchar_t path[160];
  std::swprintf(path, 160, L"\\StringFileInfo\\%04x%04x\\ProductName", translation->language,
                translation->codePage);
  wchar_t* name = nullptr;
  UINT nameLen = 0;
  if (!VerQueryValueW(buffer.data(), path, reinterpret_cast<void**>(&name), &nameLen) || !nameLen) return false;
  return std::wstring(name, nameLen > 0 ? nameLen - 1 : 0) == L"Desktop Snow";
}

// The single-file swap, done natively from inside the running process: a mapped
// image may be renamed, so no helper process and no PowerShell are involved.
bool ApplySingleExeUpdate(const std::filesystem::path& staged, std::string* why) {
  auto fail = [&](std::wstring detail) {
    if (why) *why = Narrow(detail.empty() ? L"unknown reason" : detail);
    return false;
  };
  std::error_code ec;
  if (!fs::exists(staged, ec) || fs::file_size(staged, ec) < 4096) return fail(L"the downloaded file is empty");
  if (!IsDesktopSnowExe(staged)) return fail(L"the downloaded file is not Desktop Snow");
  const fs::path exe(ExePath());
  if (exe.empty() || !fs::exists(exe, ec)) return fail(L"cannot locate the running exe");
  fs::path old = exe;
  old += L".old";
  // 1. A leftover .old from an interrupted update would block the rename.
  DeleteFileW(old.c_str());
  // 2. Rename the running image: Windows allows this while it is mapped.
  if (!MoveFileExW(exe.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING))
    return fail(L"cannot move the current exe aside (error " + std::to_wstring(GetLastError()) + L")");
  // 3. The new file takes the place of the old one.
  if (!MoveFileExW(staged.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    const DWORD error = GetLastError();
    MoveFileExW(old.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING);  // rollback
    return fail(L"cannot move the new exe into place (error " + std::to_wstring(error) + L")");
  }
  // 4. The new instance checks the single-instance mutex: tell it this is a
  // takeover (not a second launch), so it waits for this process to finish
  // instead of signalling us and exiting.
  SignalUpdateTakeover();
  // Start the new version detached, from its own folder, and leave.
  std::wstring cmd = L"\"" + exe.wstring() + L"\"";
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi{};
  const BOOL started = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                                      DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr,
                                      exe.parent_path().c_str(), &si, &pi);
  if (!started) {
    const DWORD error = GetLastError();
    // Our image still lives in the .old file: put it back so the app keeps working.
    DeleteFileW(exe.c_str());
    MoveFileExW(old.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING);
    return fail(L"cannot start the new exe (error " + std::to_wstring(error) + L")");
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return true;
}

std::filesystem::path StageRelease(const Release& release) {
  constexpr std::string_view prefix = "https://github.com";
  const AppMode mode = LaunchMode();
  // Standalone and installed builds update through the Setup installer (it
  // closes the running copy via Restart Manager and restarts it); portable
  // folders take the archive. The single-file exe is the middle fallback.
  const UpdateAsset asset = PickUpdateAssetByMode(mode, release.HasSetup(), release.HasExe(), release.HasZip());
  std::string assetUrl, digest;
  switch (asset) {
    case UpdateAsset::Setup:
      assetUrl = release.setupUrl;
      digest = release.setupDigest;
      break;
    case UpdateAsset::Exe:
      assetUrl = release.exeUrl;
      digest = release.exeDigest;
      break;
    case UpdateAsset::Zip:
      assetUrl = release.zipUrl;
      digest = release.zipDigest;
      break;
  }
  Require(assetUrl.starts_with("https://github.com/pusdy40k1337/desktop-snow/releases/download/"),
          UpdateErrorText(UpdateStage::Download, "asset origin"));
  std::string hash;
  if (!digest.empty()) {
    Require(digest.starts_with("sha256:") && digest.size() == 71 &&
                digest.find_first_not_of("0123456789abcdefABCDEF", 7) == std::string::npos,
            UpdateErrorText(UpdateStage::Checksum, "malformed sha256 digest"));
    hash = digest.substr(7);
  }
  GUID id{};
  wchar_t name[40]{};
  Require(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, name, 40),
          UpdateErrorText(UpdateStage::Extract, "temporary name"));
  const auto stage = fs::temp_directory_path() / L"DesktopSnowUpdate" / name;
  fs::create_directories(stage.parent_path());
  Require(fs::create_directory(stage), UpdateErrorText(UpdateStage::Extract, "temporary folder"));
  try {
    const fs::path original(ExePath());
    Require(original.is_absolute(), UpdateErrorText(UpdateStage::Extract, "application path"));
    auto data = json::Value::object();
    data.set("dest", Narrow(original.parent_path().wstring()));
    data.set("original", Narrow(original.wstring()));
    data.set("pid", static_cast<unsigned>(GetCurrentProcessId()));
    data.set("hash", hash);
    // The portable archive ships exactly these three files; the extraction
    // whitelist rejects anything else.
    auto files = json::Value::array();
    for (auto file : {"DesktopSnow.exe", "README.md", "desktop-snow.portable"}) files.push(file);
    data.set("files", files);
    Write(stage / L"update.json", json::dump(data), UpdateStage::Extract);
    if (asset == UpdateAsset::Setup) {
      // The installer is the standard Windows upgrade path: no self-replacing
      // exe, no antivirus memory-map fights. Download, verify its SHA-256, hand
      // the instance over and let Inno close/restart the app.
      Require(!assetUrl.empty(), UpdateErrorText(UpdateStage::Download, "no setup asset"));
      const std::string bytes =
          Fetch(L"github.com", Widen(assetUrl.substr(prefix.size())), 128 * 1024 * 1024, UpdateStage::Download);
      if (!hash.empty()) {
        Require(SameHex(Sha256Hex(bytes), hash), UpdateErrorText(UpdateStage::Checksum, "sha256 mismatch"));
      }
      const fs::path setup = stage.parent_path() / L"DesktopSnow-Setup.exe";
      Write(setup, bytes, UpdateStage::Download);
      SignalUpdateTakeover();
      RunDetached(setup, L"/VERYSILENT /SUPPRESSMSGBOXES /CLOSEAPPLICATIONS /RESTARTAPPLICATIONS /NORESTART",
                  UpdateStage::Install);
      ExitProcess(0);
    }
    if (asset == UpdateAsset::Exe) {
      // The standalone exe: verify the digest natively and swap in-process. No
      // PowerShell, no console window, no helper process. The package is
      // written beside the exe (DesktopSnow.exe.new) so both renames stay on
      // one volume and can never fail with a cross-drive copy.
      Require(!assetUrl.empty(), UpdateErrorText(UpdateStage::Download, "no exe asset"));
      const fs::path exe(ExePath());
      Require(!exe.empty(), UpdateErrorText(UpdateStage::Extract, "application path"));
      const fs::path package(NewExePathW(exe.wstring()));
      const std::string bytes =
          Fetch(L"github.com", Widen(assetUrl.substr(prefix.size())), 128 * 1024 * 1024, UpdateStage::Download);
      if (!hash.empty()) {
        Require(SameHex(Sha256Hex(bytes), hash), UpdateErrorText(UpdateStage::Checksum, "sha256 mismatch"));
      }
      std::error_code prepared;
      DeleteFileW(package.c_str());
      Write(package, bytes, UpdateStage::Download);
      std::string why;
      if (!ApplySingleExeUpdate(package, &why)) {
        std::error_code cleanup;
        fs::remove(package, cleanup);  // never leave a .new beside the exe
        throw std::runtime_error(UpdateErrorText(UpdateStage::Install, why));
      }
      // The new version is running: clean the stage and leave this process.
      std::error_code ignored;
      fs::remove_all(stage, ignored);
      ExitProcess(0);
    }
    Write(stage / L"package.zip", Fetch(L"github.com", Widen(assetUrl.substr(prefix.size())), 128 * 1024 * 1024,
                                        UpdateStage::Download),
          UpdateStage::Download);
    // Portable installs unpack the whole archive; a standalone install without
    // an exe asset takes just DesktopSnow.exe out of it and swaps that file.
    Run(SystemTool(L"WindowsPowerShell\\v1.0\\powershell.exe"),
        L"-NoProfile -NonInteractive -Command \"" + Widen(OneLine(mode == AppMode::Portable ? prepare : prepareZipToExe)) +
            L"\"",
        stage, true, UpdateStage::Extract, stage / L"prepare-log.txt");
    if (mode != AppMode::Portable) {
      std::string why;
      Require(ApplySingleExeUpdate(stage / L"package.exe", &why), UpdateErrorText(UpdateStage::Install, why));
      std::error_code ignored;
      fs::remove_all(stage, ignored);
      ExitProcess(0);
    }
    return stage;
  } catch (...) {
    std::error_code ignored;
    fs::remove_all(stage, ignored);
    throw;
  }
}

void LaunchInstaller(const std::filesystem::path& stage) {
  // No cmd.exe wrapper and no visible console: the installer runs as a hidden
  // PowerShell that logs every step to <logs>\updater.log.
  SetEnvironmentVariableW(L"DSNOW_LOG_DIR", LogDir().c_str());
  SetEnvironmentVariableW(L"DSNOW_STAGE", stage.c_str());
  Run(SystemTool(L"WindowsPowerShell\\v1.0\\powershell.exe"),
      L"-NoProfile -NonInteractive -Command \"" + Widen(OneLine(installPortable)) + L"\"", stage, false,
      UpdateStage::Install);
}
}  // namespace snow::win
