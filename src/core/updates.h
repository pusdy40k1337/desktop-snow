#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace snow {
struct Release {
  std::string tag, url, digest;  // the preferred asset: setup > exe > zip
  std::string published;         // ISO-8601 UTC from the API, empty when absent
  bool exe = false;              // url/digest name the single-file exe
  std::string setupUrl, setupDigest;  // DesktopSnow-Setup-<version>.exe
  std::string exeUrl, exeDigest;      // the bare DesktopSnow.exe
  std::string zipUrl, zipDigest;      // portable archive
  bool HasExe() const { return !exeUrl.empty(); }
  bool HasZip() const { return !zipUrl.empty(); }
  bool HasSetup() const { return !setupUrl.empty(); }
};
bool NewerVersion(std::string_view candidate, std::string_view current);
// True when both tags parse and carry the same major.minor.patch, whatever
// their suffixes ("v1.2.37-dent-pre" vs "1.2.37-pre"). A rebuild keeps the
// number but changes the tag, so the app treats it as a newer build.
bool SameVersionNumber(std::string_view a, std::string_view b);

// The update pipeline step that failed; the dialog names it next to the code.
enum class UpdateStage { Check, Download, Checksum, Extract, Install };
// "Update check failed: HTTP 403" - keeps the step and the raw status so the
// dialog says why instead of pointing at the log.
std::string UpdateErrorText(UpdateStage stage, std::string_view detail);

std::optional<Release> LatestPackage(std::string_view jsonText);
// Picks the newest release with a Windows .zip asset from the /releases/latest
// reply plus the /releases list reply. /latest is empty (HTTP 404) whenever
// every release is a preview, so the list alone must be enough.
std::optional<Release> PickRelease(std::string_view latestJson, std::string_view listJson);
// How the app was delivered: a lone exe runs standalone, the archive with the
// marker file runs portable with its data beside the exe.
enum class AppMode { Standalone, Portable, Installed };
const char* AppModeName(AppMode mode);
// Portable when the folder beside the exe holds the marker file, or a README
// that names the app (older portable builds shipped only README.md/.txt), or
// the packaging scripts of a portable copy. An install (unins000.exe beside
// the exe, or the standard install directory) takes precedence over markers.
AppMode DetectAppMode(bool markerPresent, std::string_view readmeText, bool uninstallerPresent = false,
                      bool portableScripts = false, bool defaultInstallDir = false);
// The single-file update renames the running exe to <exe>.old; every start
// removes that leftover. Returns the path to delete, empty when nothing is left.
std::wstring StaleOldPathW(std::wstring_view exe, bool oldExists);

// True when a GitHub response status means the API refused us for rate limits
// (per-IP or per-VPN quotas) rather than for a real error.
inline bool UpdateRateLimited(int status) { return status == 403 || status == 429; }

// One release named by https://github.com/<repo>/releases.atom - the feed the
// web UI serves without the API rate limit.
struct AtomRelease {
  std::string tag, published;  // "v1.2.41-pre", RFC-3339 <updated>
};
// The newest <entry> of a releases.atom document.
bool ParseAtomLatest(std::string_view xml, AtomRelease* out);
// On API limits, read GitHub's public release asset list. Only an exact link
// for the tag and a valid SHA-256 in that asset's row are eligible.
std::optional<Release> ParseExpandedReleaseAssets(const AtomRelease& release, std::string_view html);
// The asset a mode must download: a standalone (or installed) app takes the
// Setup installer first (CloseApplications/RestartApplications handle a running
// copy), then the single-file exe, then the archive to extract it from; a
// portable folder needs the archive.
enum class UpdateAsset { Setup, Exe, Zip, None };
UpdateAsset PickUpdateAssetByMode(AppMode mode, bool hasSetup, bool hasExe, bool hasZip);

// The Setup installer URL for a tag:
//   v1.2.49-pre -> .../download/v1.2.49-pre/DesktopSnow-Setup-1.2.49-pre.exe
std::string SetupUrlForTag(std::string_view tag);

// The asset URL for a tag, following the release naming convention:
//   v1.2.41-pre, exe=false -> .../download/v1.2.41-pre/DesktopSnow-1.2.41-pre-win64.zip
//   v1.2.47-pre, exe=true  -> .../download/v1.2.47-pre/DesktopSnow-1.2.47-pre-win64.exe
std::string AssetUrlForTag(std::string_view tag, bool exe = false);

std::wstring StartupCommand(std::wstring_view exe);
// Unknown installer / system arguments are harmless for an installed copy.
bool InteractiveOption(AppMode mode, std::wstring_view option);
// Drive the OS timer from monotonic milliseconds. Missed intervals are
// coalesced: resuming from sleep never queues multiple release checks.
class UpdateCheckSchedule {
 public:
  static constexpr uint32_t kStartupDelayMs = 4000;
  static constexpr uint32_t kIntervalMs = 30 * 60 * 1000;

  void SetEnabled(bool enabled, uint64_t nowMs);
  std::optional<uint32_t> WaitMs(uint64_t nowMs) const;
  bool TakeDue(uint64_t nowMs);

 private:
  std::optional<uint64_t> dueMs_;
};

// A refusal lasts only for this app session. Manual checks bypass it.
class UpdatePromptSession {
 public:
  bool ShouldOffer(const Release& release, bool manual) const;
  void Decline(const Release& release);

 private:
  bool IsAfterDeclined(const Release& release) const;
  std::string declinedTag_, declinedAt_;
};
}  // namespace snow
