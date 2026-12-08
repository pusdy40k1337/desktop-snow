#include "updater.h"
#include "platform.h"
#include "../core/json.h"

#include <winhttp.h>
#include <objbase.h>
#include <algorithm>
#include <fstream>
#include <memory>
#include <stdexcept>

namespace snow::win {
namespace {
namespace fs = std::filesystem;
using Internet = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;

void Require(bool ok, const char* why) {
  if (!ok) throw std::runtime_error(why);
}

std::string Fetch(const wchar_t* host, const std::wstring& path, size_t limit, bool allowMissing = false) {
  Internet session(WinHttpOpen(L"DesktopSnow-Updater", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0), WinHttpCloseHandle);
  Require(session && WinHttpSetTimeouts(session.get(), 8000, 10000, 15000, 30000), "WinHTTP initialization");
  Internet connection(WinHttpConnect(session.get(), host, INTERNET_DEFAULT_HTTPS_PORT, 0), WinHttpCloseHandle);
  Require(!!connection, "GitHub connection");
  Internet request(WinHttpOpenRequest(connection.get(), L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                     WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE), WinHttpCloseHandle);
  DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
  Require(request && WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy)),
          "HTTPS redirect policy");
  Require(WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
          WinHttpReceiveResponse(request.get(), nullptr), "GitHub request");
  DWORD status = 0, size = sizeof(status);
  Require(WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                              nullptr, &status, &size, nullptr) != FALSE, "HTTP status");
  if (allowMissing && status == 404) return {};
  if (status != 200) throw std::runtime_error("GitHub HTTP " + std::to_string(status));
  std::string bytes;
  char buffer[32768];
  for (;;) {
    DWORD n = 0;
    Require(WinHttpReadData(request.get(), buffer, sizeof(buffer), &n) != FALSE, "download interrupted");
    if (!n) break;
    Require(bytes.size() + n <= limit, "download too large");
    bytes.append(buffer, n);
  }
  return bytes;
}

fs::path SystemTool(const wchar_t* name) {
  wchar_t dir[MAX_PATH]{};
  const auto n = GetSystemDirectoryW(dir, MAX_PATH);
  Require(n && n < MAX_PATH, "Windows system directory");
  return fs::path(dir) / name;
}

void Run(const fs::path& exe, std::wstring args, const fs::path& cwd, bool wait) {
  std::wstring cmd = L"\"" + exe.wstring() + L"\" " + args;
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi{};
  const DWORD flags = wait ? CREATE_NO_WINDOW : DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP;
  Require(CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, flags, nullptr, cwd.c_str(), &si, &pi)
              != FALSE, "starting update helper");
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
  Require(code == 0, "ZIP verification, extraction or write permission failed");
}

void Write(const fs::path& file, const std::string& bytes) {
  std::ofstream out;
  out.exceptions(std::ios::failbit | std::ios::badbit);
  out.open(file, std::ios::binary);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  out.close();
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
if ($hash -ne $c.hash) {throw 'Checksum mismatch'};
Add-Type -AssemblyName System.IO.Compression.FileSystem;
$zip=[IO.Compression.ZipFile]::OpenRead((Join-Path $PWD 'package.zip'));
try {
  $seen=@{}; $total=0;
  foreach ($e in $zip.Entries) {
    if ($c.files -notcontains $e.FullName -or $seen.ContainsKey($e.FullName)) {throw 'Unexpected ZIP entry'};
    if ((($e.ExternalAttributes -shr 16) -band 61440) -eq 40960) {throw 'ZIP link rejected'};
    $seen[$e.FullName]=$true; $total+=$e.Length;
    if ($total -gt 268435456) {throw 'Archive too large'}
  };
  if (!$seen.ContainsKey('DesktopSnow.exe')) {throw 'Missing application'}
} finally { $zip.Dispose() };
[void][IO.Directory]::CreateDirectory((Join-Path $PWD 'new'));
& (Join-Path ([Environment]::SystemDirectory) 'tar.exe') -xf package.zip -C new;
if ($LASTEXITCODE -ne 0) {throw 'Extraction failed'};
$exe=Join-Path $PWD 'new\DesktopSnow.exe';
if ([Diagnostics.FileVersionInfo]::GetVersionInfo($exe).ProductName -ne 'Desktop Snow') {throw 'Wrong executable'};
$probe=Join-Path $c.dest ([IO.Path]::GetRandomFileName());
[IO.File]::Create($probe).Dispose(); [IO.File]::Delete($probe);
)PS";

constexpr char install[] = R"PS(
$ErrorActionPreference='Stop'; $changed=@(); $stopped=$false;
try {
  $c=Get-Content -LiteralPath .\update.json -Raw -Encoding UTF8 | ConvertFrom-Json;
  $old=Get-Process -Id $c.pid -ErrorAction SilentlyContinue;
  if ($old -and !$old.WaitForExit(60000)) {throw 'Desktop Snow did not exit'};
  $stopped=$true;
  $backup=[IO.Directory]::CreateDirectory((Join-Path $PWD 'backup')).FullName;
  foreach ($name in $c.files) {
    $src=Join-Path $PWD ('new\'+$name);
    if (![IO.File]::Exists($src)) {continue};
    $dst=Join-Path $c.dest $name;
    $bak=Join-Path $backup $name;
    if ([IO.File]::Exists($dst)) {[IO.File]::Copy($dst,$bak)};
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

Release CheckReleases() {
  constexpr auto api = L"api.github.com";
  const std::wstring base = L"/repos/pusdy40k1337/desktop-snow/releases";
  constexpr size_t limit = 4 * 1024 * 1024;
  auto best = LatestPackage(Fetch(api, base + L"/latest", limit, true));
  // GitHub excludes previews from /latest and returns 404 for preview-only repositories.
  const auto recent = LatestPackage(Fetch(api, base + L"?per_page=5", limit));
  if (recent && (!best || NewerVersion(recent->tag, best->tag))) best = recent;
  Require(best.has_value(), "no compatible GitHub release");
  return *best;
}

std::filesystem::path StageRelease(const Release& release) {
  constexpr std::string_view prefix = "https://github.com";
  Require(release.url.starts_with("https://github.com/pusdy40k1337/desktop-snow/releases/download/"), "asset origin");
  Require(release.digest.starts_with("sha256:") && release.digest.size() == 71 &&
          release.digest.find_first_not_of("0123456789abcdefABCDEF", 7) == std::string::npos, "missing SHA-256");
  GUID id{};
  wchar_t name[40]{};
  Require(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, name, 40), "temporary name");
  const auto stage = fs::temp_directory_path() / L"DesktopSnowUpdate" / name;
  fs::create_directories(stage.parent_path());
  Require(fs::create_directory(stage), "temporary folder");
  try {
    const fs::path original(ExePath());
    Require(original.is_absolute(), "application path");
    auto data = json::Value::object();
    data.set("dest", Narrow(original.parent_path().wstring()));
    data.set("original", Narrow(original.wstring()));
    data.set("pid", static_cast<unsigned>(GetCurrentProcessId()));
    data.set("hash", release.digest.substr(7));
    auto files = json::Value::array();
    for (auto file : {"START.cmd", "TEST.cmd", "FULLSCREEN-CHECK.cmd", "run.cmd", "harness.cmd",
                      "README.txt", "SnowHarness.exe", "DesktopSnow.exe"}) files.push(file);
    data.set("files", files);
    Write(stage / L"update.json", json::dump(data));
    Write(stage / L"package.zip", Fetch(L"github.com", Widen(release.url.substr(prefix.size())), 128 * 1024 * 1024));
    Run(SystemTool(L"WindowsPowerShell\\v1.0\\powershell.exe"),
        L"-NoProfile -NonInteractive -Command \"" + Widen(OneLine(prepare)) + L"\"", stage, true);
    Write(stage / L"update.cmd",
          "@echo off\r\n\"%SystemRoot%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe\" "
          "-NoProfile -NonInteractive -Command \"" + OneLine(install) +
          "\"\r\nif errorlevel 1 exit /b 1\r\ncd .. && rmdir /s /q \"" + Narrow(name) + "\"\r\n");
    return stage;
  } catch (...) {
    std::error_code ignored;
    fs::remove_all(stage, ignored);
    throw;
  }
}

void LaunchInstaller(const std::filesystem::path& stage) {
  Run(SystemTool(L"cmd.exe"), L"/d /v:off /c update.cmd", stage, false);
}
}  // namespace snow::win
