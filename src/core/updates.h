#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace snow {
struct Release {
  std::string tag, url, digest;
  std::string published;  // ISO-8601 UTC from the API, empty when absent
  // True when the release offers the standalone DesktopSnow.exe: it replaces the
  // running file in place, the .zip stays the fallback for older releases.
  bool exe = false;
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
// The portable ZIP URL for a tag, following the asset naming convention:
// v1.2.41-pre -> .../download/v1.2.41-pre/DesktopSnow-1.2.41-pre-win64.zip
std::string AssetUrlForTag(std::string_view tag);

std::wstring StartupCommand(std::wstring_view exe);
bool InteractiveOption(std::wstring_view option);
}  // namespace snow
