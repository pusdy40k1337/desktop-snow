#include "updater.h"
#include "../core/portable_package.h"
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

constexpr char prepareZip[] = R"PS(
$ErrorActionPreference='Stop';
$c=Get-Content -LiteralPath .\update.json -Raw -Encoding UTF8 | ConvertFrom-Json;
$stream=[IO.File]::OpenRead((Join-Path $PWD 'package.zip'));
$sha=[Security.Cryptography.SHA256]::Create();
try {$hash=[BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-','')} finally {$stream.Dispose(); $sha.Dispose()};
if ($c.hash -and $hash -ne $c.hash) {throw ('Checksum mismatch: expected '+$c.hash+', got '+$hash)};
Add-Type -AssemblyName System.IO.Compression.FileSystem;
$zip=[IO.Compression.ZipFile]::OpenRead((Join-Path $PWD 'package.zip'));
$newDir=Join-Path $PWD 'new';
try {
  if ($zip.Entries.Count -gt 128) {throw 'Too many ZIP entries'};
  $seen=@{}; $total=0; $rootEntries=@();
  foreach ($e in $zip.Entries) {
    $name=$e.FullName;
    if ([string]::IsNullOrEmpty($name) -or $seen.ContainsKey($name)) {throw 'Invalid or duplicate ZIP entry'};
    $seen[$name]=$true;
    $attrs=$e.ExternalAttributes;
    $unixType=($attrs -shr 16) -band 61440;
    if (($attrs -band 1024) -or ($unixType -notin 0,16384,32768)) {throw 'ZIP link or special file rejected'};
    if ($name.EndsWith('/')) {
      if ($e.Length -ne 0 -or $unixType -eq 32768 -or $name -cnotmatch '^(?:[A-Za-z0-9_. -]+/)+$' -or
          $name -match '(^|/)\.{1,2}(/|$)') {throw 'Unsafe ZIP directory entry'};
      continue
    };
    if (($attrs -band 16) -or $unixType -eq 16384 -or $c.files -cnotcontains $name) {throw ('Unexpected ZIP entry: '+$name)};
    if ($e.Length -lt 0 -or $e.Length -gt (268435456-$total)) {throw 'ZIP expands beyond the size limit'};
    $total+=$e.Length;
    $rootEntries+=$e
  };
  [void][IO.Directory]::CreateDirectory($newDir);
  $buffer=New-Object byte[] 65536;
  foreach ($e in $rootEntries) {
    $target=Join-Path $newDir $e.FullName;
    $inputStream=$e.Open();
    try {
      $outputStream=[IO.File]::Open($target,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None);
      try {
        $written=0;
        while (($n=$inputStream.Read($buffer,0,$buffer.Length)) -gt 0) {
          $written+=$n;
          if ($written -gt $e.Length) {throw 'ZIP entry expands beyond its declared size'};
          $outputStream.Write($buffer,0,$n)
        };
        if ($written -ne $e.Length) {throw 'ZIP entry length mismatch'}
      } finally {$outputStream.Dispose()}
    } finally {$inputStream.Dispose()}
  }
} finally {$zip.Dispose()};
$exe=Join-Path $newDir 'DesktopSnow.exe';
if (!(Test-Path -LiteralPath $exe -PathType Leaf) -or
    [Diagnostics.FileVersionInfo]::GetVersionInfo($exe).ProductName -ne 'Desktop Snow') {throw 'Wrong or missing executable'};
if ($c.portable) {
  $probe=Join-Path $c.dest ([IO.Path]::GetRandomFileName());
  [IO.File]::Open($probe,[IO.FileMode]::CreateNew).Dispose();
  [IO.File]::Delete($probe)
};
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

constexpr char installExeFallback[] = R"PS(
$ErrorActionPreference='Stop';
$c=Get-Content -LiteralPath .\update.json -Raw -Encoding UTF8 | ConvertFrom-Json;
$dst=[string]$c.original; $old=$null; $stopped=$false; $backedUp=$false;
try {
  $old=Get-Process -Id $c.pid -ErrorAction SilentlyContinue;
  if ($old -and !$old.WaitForExit(60000)) {throw 'Desktop Snow did not exit'};
  $stopped=$true;
  $src=Join-Path $PWD 'package.exe';
  $bak=Join-Path $PWD 'previous.exe';
  if ([Diagnostics.FileVersionInfo]::GetVersionInfo($src).ProductName -ne 'Desktop Snow') {throw 'Wrong executable'};
  [IO.File]::Copy($dst,$bak);
  $backedUp=$true;
  for ($try=1; ; ++$try) {
    try { [IO.File]::Copy($src,$dst,$true); break }
    catch { if ($try -ge 20) {throw}; Start-Sleep -Milliseconds 250 }
  };
  Start-Process -FilePath $dst -WorkingDirectory $c.dest;
  [IO.File]::Delete($bak);
  exit 0
} catch {
  $reason=$_.Exception.Message;
  if ($backedUp) {
    try { [IO.File]::Copy($bak,$dst,$true) } catch { $reason+=' Rollback failed; backup: '+$bak }
  };
  if ($stopped) { Start-Process -FilePath $dst -WorkingDirectory $c.dest -ErrorAction SilentlyContinue };
  Add-Type -AssemblyName System.Windows.Forms;
  [Windows.Forms.MessageBox]::Show(('Update failed. '+$reason),'Desktop Snow');
  exit 1
}
)PS";
fs::path CreateUpdateStage() {
  GUID id{};
  wchar_t name[40]{};
  Require(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, name, 40),
          UpdateErrorText(UpdateStage::Extract, "temporary name"));
  const auto stage = fs::temp_directory_path() / L"DesktopSnowUpdate" / name;
  fs::create_directories(stage.parent_path());
  Require(fs::create_directory(stage), UpdateErrorText(UpdateStage::Extract, "temporary folder"));
  return stage;
}

void AddPortableZipPlan(json::Value& data, bool checkDestination) {
  // The helper materializes only these regular files, then the portable
  // checker below verifies that they form one complete release layout.
  auto files = json::Value::array();
  for (const auto file : kPortablePackageFiles) files.push(std::string(file));
  for (const auto file : kLegacyPortablePackageFiles)
    if (file != "DesktopSnow.exe") files.push(std::string(file));
  data.set("files", files);
  data.set("portable", checkDestination);
}

void PreparePortableZip(const fs::path& stage) {
  Run(SystemTool(L"WindowsPowerShell\\v1.0\\powershell.exe"),
      L"-NoProfile -NonInteractive -Command \"" + Widen(OneLine(prepareZip)) + L"\"",
      stage, true, UpdateStage::Extract, stage / L"prepare-log.txt");
  std::vector<std::string> entries;
  const auto extracted = stage / L"new";
  for (const auto& entry : fs::directory_iterator(extracted))
    entries.push_back(Narrow(entry.path().filename().wstring()));
  Require(DetectPortablePackageLayout(entries) != PortablePackageLayout::Invalid,
          UpdateErrorText(UpdateStage::Extract, "unexpected portable ZIP layout"));
}

}  // namespace

bool ValidatePortableZip(const std::filesystem::path& zip, std::string& error) {
  fs::path stage;
  const auto cleanup = [&] {
    if (stage.empty()) return;
    std::error_code ignored;
    fs::remove_all(stage, ignored);
  };
  try {
    Require(fs::file_size(zip) <= 128 * 1024 * 1024,
            UpdateErrorText(UpdateStage::Extract, "ZIP exceeds download size limit"));
    stage = CreateUpdateStage();
    fs::copy_file(zip, stage / L"package.zip");
    auto data = json::Value::object();
    AddPortableZipPlan(data, false);
    Write(stage / L"update.json", json::dump(data), UpdateStage::Extract);
    PreparePortableZip(stage);
    cleanup();
    return true;
  } catch (const std::exception& e) {
    error = e.what();
    cleanup();
    return false;
  }
}

// The Atom feed identifies the tag when the API is throttled. Fetch the
// public asset list as well: do not guess a ZIP URL or skip integrity checks.
Release CheckFeed() {
  const std::string xml =
      Fetch(L"github.com", L"/pusdy40k1337/desktop-snow/releases.atom", 1024 * 1024, UpdateStage::Check);
  AtomRelease atom;
  Require(ParseAtomLatest(xml, &atom), UpdateErrorText(UpdateStage::Check, "release feed named no version"));
  Require(!atom.tag.empty() &&
              atom.tag.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") ==
                  std::string::npos,
          UpdateErrorText(UpdateStage::Check, "invalid release tag"));
  const auto html = Fetch(L"github.com", L"/pusdy40k1337/desktop-snow/releases/expanded_assets/" + Widen(atom.tag),
                          1024 * 1024, UpdateStage::Check);
  const auto release = ParseExpandedReleaseAssets(atom, html);
  const bool portable = LaunchMode() == AppMode::Portable;
  // An incomplete public listing must never send an installed/standalone app
  // down the ZIP extraction path while the installer metadata is unavailable.
  Require(release && (portable ? release->HasZip() : release->HasSetup()),
          UpdateErrorText(UpdateStage::Check, portable ? "verified portable ZIP not found" : "verified installer not found"));
  return *release;
}

Release CheckReleases() {
  constexpr auto api = L"api.github.com";
  const std::wstring base = L"/repos/pusdy40k1337/desktop-snow/releases";
  constexpr size_t limit = 4 * 1024 * 1024;
  // /latest answers 404 whenever every release is a preview, so the list is
  // always fetched and the newest release with a Windows .zip asset wins.
  std::string latest;
  std::optional<Release> best;
  try {
    latest = Fetch(api, base + L"/latest", limit, UpdateStage::Check, true);
    best = PickRelease(latest, Fetch(api, base + L"?per_page=10", limit, UpdateStage::Check));
  } catch (const HttpError& apiError) {
    if (!UpdateRateLimited(apiError.status)) throw;
    // The per-IP quota is gone (VPN or shared address): the web feed still works.
    try {
      return CheckFeed();
    } catch (const std::exception& feedError) {
      if (const auto stable = LatestPackage(latest);
          stable && (LaunchMode() == AppMode::Portable ? stable->HasZip() : stable->HasSetup()))
        return *stable;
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

void LaunchSetupUpdate(const std::filesystem::path& setup) {
  std::wstring args = L"/VERYSILENT /SUPPRESSMSGBOXES /CLOSEAPPLICATIONS /RESTARTAPPLICATIONS /NORESTART /DSNOWRELAUNCH=1";
  const fs::path dir = fs::path(ExePath()).parent_path();
  if (LaunchMode() == AppMode::Installed) args += L" /DIR=\"" + dir.wstring() + L"\"";
  // Inno remembers the task from the previous installation; explicitly
  // carry both states selected later in the actual app.
  args += AutostartEnabled() ? L" /MERGETASKS=startwithwindows" : L" /MERGETASKS=!startwithwindows";
  args += L" /LOG=\"" + (setup.parent_path() / L"setup.log").wstring() + L"\"";
  SignalUpdateTakeover();
  RunDetached(setup, args, UpdateStage::Install);
}

std::filesystem::path StageRelease(const Release& release) {
  constexpr std::string_view prefix = "https://github.com";
  const AppMode mode = LaunchMode();
  // Standalone and installed builds update through the Setup installer (it
  // restarts after success); portable folders take the archive. Older releases
  // can still update using a detached fallback, after the old image exits.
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
    case UpdateAsset::None:
      throw std::runtime_error(UpdateErrorText(UpdateStage::Download, "no compatible release asset"));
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
  const auto stage = CreateUpdateStage();
  try {
    const fs::path original(ExePath());
    Require(original.is_absolute(), UpdateErrorText(UpdateStage::Extract, "application path"));
    auto data = json::Value::object();
    data.set("dest", Narrow(original.parent_path().wstring()));
    data.set("original", Narrow(original.wstring()));
    data.set("pid", static_cast<unsigned>(GetCurrentProcessId()));
    data.set("hash", hash);
    AddPortableZipPlan(data, mode == AppMode::Portable);
    Write(stage / L"update.json", json::dump(data), UpdateStage::Extract);
    if (asset == UpdateAsset::Setup || asset == UpdateAsset::Exe) {
      Require(!hash.empty(), UpdateErrorText(UpdateStage::Checksum, "missing SHA-256 digest"));
      const std::string bytes =
          Fetch(L"github.com", Widen(assetUrl.substr(prefix.size())), 128 * 1024 * 1024, UpdateStage::Download);
      Require(SameHex(Sha256Hex(bytes), hash), UpdateErrorText(UpdateStage::Checksum, "sha256 mismatch"));
      Write(stage / (asset == UpdateAsset::Setup ? L"DesktopSnow-Setup.exe" : L"package.exe"),
            bytes, UpdateStage::Download);
      return stage;
    }
    Write(stage / L"package.zip", Fetch(L"github.com", Widen(assetUrl.substr(prefix.size())), 128 * 1024 * 1024,
                                        UpdateStage::Download),
          UpdateStage::Download);
    PreparePortableZip(stage);
    // A standalone fallback uses only the app, never the launch scripts.
    if (mode != AppMode::Portable) fs::rename(stage / L"new" / L"DesktopSnow.exe", stage / L"package.exe");
    return stage;
  } catch (...) {
    std::error_code ignored;
    fs::remove_all(stage, ignored);
    throw;
  }
}

void LaunchInstaller(const std::filesystem::path& stage) {
  const fs::path setup = stage / L"DesktopSnow-Setup.exe";
  if (fs::exists(setup)) {
    LaunchSetupUpdate(setup);
    return;
  }
  const auto script = fs::exists(stage / L"package.exe") ? installExeFallback : installPortable;
  // No cmd.exe wrapper and no visible console: the installer runs as a hidden
  // PowerShell that logs every step to <logs>\updater.log.
  SetEnvironmentVariableW(L"DSNOW_LOG_DIR", LogDir().c_str());
  SetEnvironmentVariableW(L"DSNOW_STAGE", stage.c_str());
  Run(SystemTool(L"WindowsPowerShell\\v1.0\\powershell.exe"),
      L"-NoProfile -NonInteractive -Command \"" + Widen(OneLine(script)) + L"\"", stage, false,
      UpdateStage::Install);
}
}  // namespace snow::win
