#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace snow {
struct Release {
  std::string tag, url, digest;
  std::string published;  // ISO-8601 UTC from the API, empty when absent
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
std::wstring StartupCommand(std::wstring_view exe);
bool InteractiveOption(std::wstring_view option);
}  // namespace snow
