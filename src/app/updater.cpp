#include "updater.h"
#include "platform.h"
#include "../core/json.h"

#include <winhttp.h>
#include <objbase.h>
#include <algorithm>
#include <fstream>
#include <memory>
#include <stdexcept>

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
  const DWORD flags = wait ? CREATE_NO_WINDOW : DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP;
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
[void][IO.Directory]::CreateDirectory((Join-Path $PWD 'new'));
& (Join-Path ([Environment]::SystemDirectory) 'tar.exe') -xf package.zip -C new;
if ($LASTEXITCODE -ne 0) {throw 'Extraction failed'} ;
$exe=Join-Path $PWD 'new\DesktopSnow.exe';
if ([Diagnostics.FileVersionInfo]::GetVersionInfo($exe).ProductName -ne 'Desktop Snow') {throw 'Wrong executable'} ;
$probe=Join-Path $c.dest ([IO.Path]::GetRandomFileName());
[IO.File]::Create($probe).Dispose(); [IO.File]::Delete($probe);
)PS";

constexpr char prepareExe[] = R"PS(
$ErrorActionPreference='Stop';
$c=Get-Content -LiteralPath .\update.json -Raw -Encoding UTF8 | ConvertFrom-Json;
$hash=(Get-FileHash -LiteralPath .\package.exe -Algorithm SHA256).Hash.ToLower();
if ($c.hash -and $hash -ne $c.hash) {throw ('Checksum mismatch: expected '+$c.hash+', got '+$hash)} ;
if ([Diagnostics.FileVersionInfo]::GetVersionInfo((Join-Path $PWD 'package.exe')).ProductName -ne 'Desktop Snow') {throw 'Wrong executable'} ;
)PS";

constexpr char installPortable[] = R"PS(
$ErrorActionPreference='Stop'; $changed=@(); $stopped=$false;
try {
  $c=Get-Content -LiteralPath .\update.json -Raw -Encoding UTF8 | ConvertFrom-Json;
  $old=Get-Process -Id $c.pid -ErrorAction SilentlyContinue;
  if ($old -and !$old.WaitForExit(60000)) {throw 'Desktop Snow did not exit'} ;
  $stopped=$true;
  $dst=Join-Path $c.dest 'DesktopSnow.exe';
  $bak=Join-Path $c.dest 'DesktopSnow.exe.old';
  if ([IO.File]::Exists($bak)) {[IO.File]::Delete($bak)} ;
  if ([IO.File]::Exists($dst)) {[IO.File]::Move($dst,$bak)} ;
  try {
    foreach ($name in $c.files) {
      $src=Join-Path $PWD ('new\'+$name);
      if (![IO.File]::Exists($src)) {continue} ;
      $target=Join-Path $c.dest $name;
      [IO.File]::Copy($src,$target,$true);
      $changed+=$name
    };
    if (![IO.File]::Exists($dst)) {throw 'Missing application'} ;
    if ([Diagnostics.FileVersionInfo]::GetVersionInfo($dst).ProductName -ne 'Desktop Snow') {throw 'Wrong executable'}
  } catch {
    if ([IO.File]::Exists($dst)) {[IO.File]::Delete($dst)} ;
    if ([IO.File]::Exists($bak)) {[IO.File]::Move($bak,$dst)} ;
    throw
  };
  Start-Process -FilePath $dst -WorkingDirectory $c.dest;
  if ([IO.File]::Exists($bak)) {[IO.File]::Delete($bak)} ;
  exit 0
} catch {
  Add-Type -AssemblyName System.Windows.Forms;
  [Windows.Forms.MessageBox]::Show(('Update failed. '+$_.Exception.Message+' Backup folder: '+$PWD),'Desktop Snow');
  exit 1
}
)PS";

constexpr char installExe[] = R"PS(
$ErrorActionPreference='Stop';
try {
  $c=Get-Content -LiteralPath .\update.json -Raw -Encoding UTF8 | ConvertFrom-Json;
  # Wait for the running app to release its own file (60 s is plenty).
  $deadline=(Get-Date).AddSeconds(60);
  while (Get-Process -Id $c.pid -ErrorAction SilentlyContinue) {
    if ((Get-Date) -gt $deadline) {throw 'Desktop Snow did not exit'}
    Start-Sleep -Milliseconds 300
  };
  $hash=(Get-FileHash -LiteralPath .\package.exe -Algorithm SHA256).Hash.ToLower();
  if ($c.hash -and $hash -ne $c.hash) {throw ('Checksum mismatch: expected '+$c.hash+', got '+$hash)} ;
  $dst=Join-Path $c.dest 'DesktopSnow.exe';
  $old=Join-Path $c.dest 'DesktopSnow.exe.old';
  if ([IO.File]::Exists($old)) {[IO.File]::Delete($old)} ;
  $had=[IO.File]::Exists($dst);
  if ($had) {[IO.File]::Move($dst,$old)} ;
  try {
    [IO.File]::Copy((Join-Path $PWD 'package.exe'),$dst,$true);
    if ([Diagnostics.FileVersionInfo]::GetVersionInfo($dst).ProductName -ne 'Desktop Snow') {throw 'Wrong executable'} ;
    $probe=Join-Path $c.dest ([IO.Path]::GetRandomFileName());
    [IO.File]::Create($probe).Dispose(); [IO.File]::Delete($probe)
  } catch {
    if ([IO.File]::Exists($dst)) {[IO.File]::Delete($dst)} ;
    if ($had -and [IO.File]::Exists($old)) {[IO.File]::Move($old,$dst)} ;
    throw
  };
  Start-Process -FilePath $dst -WorkingDirectory $c.dest;
  if ([IO.File]::Exists($old)) {[IO.File]::Delete($old)} ;
  exit 0
} catch {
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
  r.url = AssetUrlForTag(atom.tag);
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

std::filesystem::path StageRelease(const Release& release) {
  constexpr std::string_view prefix = "https://github.com";
  const AppMode mode = LaunchMode();
  // A lone exe updates through the single-file asset when the release has one;
  // the archive is used for portable installs and as the fallback, since the
  // exe can always be taken out of it.
  const bool singleFile = release.HasExe() && (mode == AppMode::Standalone || !release.HasZip());
  const std::string& assetUrl = singleFile ? release.url : (release.HasZip() ? release.zipUrl : release.url);
  const std::string& digest = singleFile ? release.digest : (release.HasZip() ? release.zipDigest : release.digest);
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
    if (singleFile) {
      // The standalone exe: one file to swap. The script waits for this process
      // to exit, checks the digest, replaces DesktopSnow.exe through .old and
      // restarts it; a failed check puts the previous exe back.
      Write(stage / L"package.exe",
            Fetch(L"github.com", Widen(assetUrl.substr(prefix.size())), 128 * 1024 * 1024, UpdateStage::Download),
            UpdateStage::Download);
      Run(SystemTool(L"WindowsPowerShell\\v1.0\\powershell.exe"),
          L"-NoProfile -NonInteractive -Command \"" + Widen(OneLine(prepareExe)) + L"\"", stage, true,
          UpdateStage::Extract, stage / L"prepare-log.txt");
      Write(stage / L"update.cmd",
            "@echo off\r\n\"%SystemRoot%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe\" "
            "-NoProfile -NonInteractive -Command \"" + OneLine(installExe) +
            "\"\r\nif errorlevel 1 exit /b 1\r\ncd .. && rmdir /s /q \"" + Narrow(name) + "\"\r\n",
            UpdateStage::Install);
      return stage;
    }
    Write(stage / L"package.zip", Fetch(L"github.com", Widen(assetUrl.substr(prefix.size())), 128 * 1024 * 1024,
                                        UpdateStage::Download),
          UpdateStage::Download);
    // Portable installs unpack the whole archive; a standalone install without
    // an exe asset takes just DesktopSnow.exe out of it and swaps that file.
    const char* prepareScript = mode == AppMode::Portable ? prepare : prepareZipToExe;
    const char* installScript = mode == AppMode::Portable ? installPortable : installExe;
    Run(SystemTool(L"WindowsPowerShell\\v1.0\\powershell.exe"),
        L"-NoProfile -NonInteractive -Command \"" + Widen(OneLine(prepareScript)) + L"\"", stage, true,
        UpdateStage::Extract, stage / L"prepare-log.txt");
    Write(stage / L"update.cmd",
          "@echo off\r\n\"%SystemRoot%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe\" "
          "-NoProfile -NonInteractive -Command \"" + OneLine(installScript) +
          "\"\r\nif errorlevel 1 exit /b 1\r\ncd .. && rmdir /s /q \"" + Narrow(name) + "\"\r\n",
          UpdateStage::Install);
    return stage;
  } catch (...) {
    std::error_code ignored;
    fs::remove_all(stage, ignored);
    throw;
  }
}

void LaunchInstaller(const std::filesystem::path& stage) {
  Run(SystemTool(L"cmd.exe"), L"/d /v:off /c update.cmd", stage, false, UpdateStage::Install);
}
}  // namespace snow::win
