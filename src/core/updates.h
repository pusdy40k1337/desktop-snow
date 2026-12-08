#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace snow {
struct Release {
  std::string tag, url, digest;  // the preferred asset: the standalone exe when offered
  std::string published;         // ISO-8601 UTC from the API, empty when absent
  // True when url/digest name the standalone DesktopSnow.exe; a portable update
  // always needs the archive, so both URLs travel together.
  bool exe = false;
  std::string zipUrl, zipDigest;
  bool HasExe() const { return exe; }
  bool HasZip() const { return !zipUrl.empty(); }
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
enum class AppMode { Standalone, Portable };
// Portable when the folder beside the exe holds the marker file, or a README
// that names the app (older portable builds shipped only README.md/.txt).
AppMode DetectAppMode(bool markerPresent, std::string_view readmeText);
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
// The asset a mode must download: a standalone install takes the single-file
// exe when the release has one (the archive is only a fallback to extract it
// from), a portable install needs the archive.
enum class UpdateAsset { Exe, Zip };
UpdateAsset PickUpdateAssetByMode(AppMode mode, bool hasExe, bool hasZip);
// <exe>.new: the verified package is staged beside the exe, so the swap is a
// same-volume rename, never a cross-drive copy that could fail.
std::wstring NewExePathW(std::wstring_view exe);

// The asset URL for a tag, following the release naming convention:
//   v1.2.41-pre, exe=false -> .../download/v1.2.41-pre/DesktopSnow-1.2.41-pre-win64.zip
//   v1.2.47-pre, exe=true  -> .../download/v1.2.47-pre/DesktopSnow-1.2.47-pre-win64.exe
std::string AssetUrlForTag(std::string_view tag, bool exe = false);

std::wstring StartupCommand(std::wstring_view exe);
bool InteractiveOption(std::wstring_view option);
}  // namespace snow
