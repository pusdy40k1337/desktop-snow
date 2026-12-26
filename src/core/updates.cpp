#include "updates.h"
#include "json.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <utility>
#include <vector>

namespace snow {
namespace {
struct Version {
  std::array<unsigned, 3> number{};
  std::vector<std::string_view> suffix;
};

bool Digits(std::string_view s) {
  return !s.empty() && s.find_first_not_of("0123456789") == s.npos;
}

std::optional<Version> Parse(std::string_view s) {
  if (s.starts_with('v')) s.remove_prefix(1);
  Version v;
  for (int i = 0; i < 3; ++i) {
    if (s.empty()) return {};
    auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v.number[i]);
    if (ec != std::errc{}) return {};
    s.remove_prefix(end - s.data());
    if (i < 2) {
      if (!s.starts_with('.')) return {};
      s.remove_prefix(1);
    }
  }
  if (s.empty()) return v;
  if (!s.starts_with('-')) return {};
  do {
    s.remove_prefix(1);
    const auto id = s.substr(0, s.find('.'));
    if (id.empty() || id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") != id.npos)
      return {};
    v.suffix.push_back(id);
    s.remove_prefix(id.size());
  } while (!s.empty());
  return v;
}

bool NumberGreater(std::string_view candidate, std::string_view current) {
  const auto a = Parse(candidate), b = Parse(current);
  return a && b && a->number > b->number;
}

// A release body may publish "SHA-256: <64 hex>" when the asset itself has no
// digest (uploads made before GitHub added the field).
std::string BodyDigest(std::string_view body) {
  std::string lower(body);
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  for (auto at = lower.find("sha256"); at != std::string::npos; at = lower.find("sha256", at + 1)) {
    size_t p = at + 6;
    while (p < lower.size() && (lower[p] == ':' || lower[p] == ' ' || lower[p] == '=' || lower[p] == '-')) ++p;
    if (p + 64 <= lower.size()) {
      const auto hex = std::string_view(body).substr(p, 64);
      if (hex.find_first_not_of("0123456789abcdefABCDEF") == std::string_view::npos)
        return "sha256:" + std::string(hex);
    }
  }
  return {};
}
}  // namespace

bool NewerVersion(std::string_view candidate, std::string_view current) {
  const auto a = Parse(candidate), b = Parse(current);
  if (!a || !b) return false;
  if (a->number != b->number) return a->number > b->number;
  if (a->suffix.empty() != b->suffix.empty()) return a->suffix.empty();
  for (size_t i = 0; i < std::min(a->suffix.size(), b->suffix.size()); ++i) {
    const auto x = a->suffix[i], y = b->suffix[i];
    if (x == y) continue;
    if (Digits(x) != Digits(y)) return !Digits(x);
    if (Digits(x) && x.size() != y.size()) return x.size() > y.size();
    return x > y;
  }
  return a->suffix.size() > b->suffix.size();
}

bool SameVersionNumber(std::string_view a, std::string_view b) {
  const auto x = Parse(a), y = Parse(b);
  return x && y && x->number == y->number;
}

std::string UpdateErrorText(UpdateStage stage, std::string_view detail) {
  std::string text = stage == UpdateStage::Check      ? "Update check failed"
                     : stage == UpdateStage::Download ? "Download failed"
                     : stage == UpdateStage::Checksum ? "SHA-256 verification failed"
                     : stage == UpdateStage::Extract  ? "Extraction failed"
                                                      : "Install failed";
  if (!detail.empty()) {
    text += ": ";
    text += detail;
  }
  return text;
}

std::optional<Release> LatestPackage(std::string_view text) {
  json::Value root;
  if (!json::parse(text, root)) return {};
  std::optional<Release> best;
  auto better = [&](std::string_view tag, std::string_view published) {
    if (!best) return true;
    if (NumberGreater(tag, best->tag)) return true;
    // Same number: the later publication wins. The list endpoint does not
    // guarantee chronological order for rebuilds, so position proves nothing.
    return SameVersionNumber(tag, best->tag) && published > best->published;
  };
  auto inspect = [&](const json::Value& item) {
    const auto tag = item["tag_name"].asString();
    if (item["draft"].asBool() || !Parse(tag)) return;
    auto published = item["published_at"].asString();
    if (published.empty()) published = item["created_at"].asString();
    if (!better(tag, published)) return;
    const auto prefix = "https://github.com/pusdy40k1337/desktop-snow/releases/download/" + tag + "/";
    // Both assets travel together: a lone exe updates standalone installs, the
    // archive serves portable ones (and older releases without an exe).
    std::string exeUrl, exeDigest, versionedExeUrl, versionedExeDigest, zipUrl, zipDigest;
    std::string setupUrl, setupDigest;
    for (const auto& asset : item["assets"].elements()) {
      const auto name = asset["name"].asString(), url = asset["browser_download_url"].asString();
      if (name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != name.npos ||
          url != prefix + name) continue;
      auto digest = asset["digest"].asString();
      if (digest.empty()) digest = BodyDigest(item["body"].asString());
      std::string lower = name;
      std::transform(lower.begin(), lower.end(), lower.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (lower.starts_with("desktopsnow-setup-") && lower.ends_with(".exe")) {
        // Prefer the canonical installer when multiple variants are present.
        if (setupUrl.empty() || lower == "desktopsnow-setup-" + (tag[0] == 'v' ? tag.substr(1) : tag) + ".exe") {
          setupUrl = url;
          setupDigest = digest;
        }
      } else if (name == "DesktopSnow.exe") {
        exeUrl = url;
        exeDigest = digest;
      } else if (name.starts_with("DesktopSnow-") && name.ends_with(".exe")) {
        // The versioned single-file asset; the plain name wins when both exist.
        versionedExeUrl = url;
        versionedExeDigest = digest;
      } else if (name.ends_with(".zip") &&
                 (zipUrl.empty() || (name.find("win64") != name.npos && zipUrl.find("win64") == std::string::npos))) {
        zipUrl = url;
        zipDigest = digest;
      }
    }
    if (exeUrl.empty() && !versionedExeUrl.empty()) {
      exeUrl = versionedExeUrl;
      exeDigest = versionedExeDigest;
    }
    if (setupUrl.empty() && exeUrl.empty() && zipUrl.empty()) return;
    const std::string preferredUrl = !setupUrl.empty() ? setupUrl : (exeUrl.empty() ? zipUrl : exeUrl);
    const std::string preferredDigest = !setupUrl.empty() ? setupDigest : (exeUrl.empty() ? zipDigest : exeDigest);
    Release candidate;
    candidate.tag = tag;
    candidate.url = preferredUrl;
    candidate.digest = preferredDigest;
    candidate.published = published;
    candidate.exe = setupUrl.empty() && !exeUrl.empty();
    candidate.setupUrl = setupUrl;
    candidate.setupDigest = setupDigest;
    candidate.exeUrl = exeUrl;
    candidate.exeDigest = exeDigest;
    candidate.zipUrl = zipUrl;
    candidate.zipDigest = zipDigest;
    best = candidate;
  };
  if (root.isArray()) {
    for (const auto& item : root.elements()) inspect(item);
  } else inspect(root);
  return best;
}

std::optional<Release> PickRelease(std::string_view latestJson, std::string_view listJson) {
  const auto latest = LatestPackage(latestJson);
  const auto recent = LatestPackage(listJson);
  if (!latest) return recent;
  if (!recent) return latest;
  if (NumberGreater(recent->tag, latest->tag)) return recent;
  if (SameVersionNumber(recent->tag, latest->tag) && recent->published > latest->published) return recent;
  return latest;
}

bool ParseAtomLatest(std::string_view xml, AtomRelease* out) {
  if (!out) return false;
  std::string bestTag, bestWhen;
  std::size_t pos = 0;
  while ((pos = xml.find("<entry>", pos)) != std::string_view::npos) {
    const std::size_t end = xml.find("</entry>", pos);
    if (end == std::string_view::npos) break;
    const std::string_view entry = xml.substr(pos, end - pos);
    std::string tag, when;
    // <link ... href="https://github.com/<owner>/<repo>/releases/tag/<tag>"/>
    const std::size_t link = entry.find("/releases/tag/");
    if (link != std::string_view::npos) {
      const std::size_t from = link + 14;
      std::size_t to = from;
      while (to < entry.size() && entry[to] != '"' && entry[to] != '<' && entry[to] != '?' &&
             entry[to] != '\'' && entry[to] != '&') ++to;
      tag = std::string(entry.substr(from, to - from));
    }
    const std::size_t u0 = entry.find("<updated>");
    const std::size_t u1 = entry.find("</updated>", u0 == std::string_view::npos ? 0 : u0);
    if (u0 != std::string_view::npos && u1 != std::string_view::npos && u1 > u0)
      when = std::string(entry.substr(u0 + 9, u1 - u0 - 9));
    if (!tag.empty() && (bestTag.empty() || when > bestWhen)) {
      bestTag = tag;
      bestWhen = when;
    }
    pos = end + 8;
  }
  if (bestTag.empty()) return false;
  out->tag = bestTag;
  out->published = bestWhen;
  return true;
}

std::optional<Release> ParseExpandedReleaseAssets(const AtomRelease& release, std::string_view html) {
  if (!Parse(release.tag)) return std::nullopt;
  const std::string path = "/pusdy40k1337/desktop-snow/releases/download/" + release.tag + "/";
  const std::string href = "href=\"" + path;
  constexpr std::string_view digestAttr = "value=\"sha256:";
  auto item = json::Value::object();
  item.set("tag_name", release.tag);
  item.set("published_at", release.published);
  auto assets = json::Value::array();
  for (size_t pos = 0; (pos = html.find("<li ", pos)) != html.npos;) {
    const auto end = html.find("</li>", pos);
    if (end == html.npos) break;
    const auto row = html.substr(pos, end - pos);
    pos = end + 5;
    const auto link = row.find(href);
    if (link == row.npos) continue;
    const auto from = link + href.size();
    const auto to = row.find('"', from);
    if (to == row.npos || to == from) continue;
    const auto name = row.substr(from, to - from);
    if (name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != name.npos)
      continue;
    const auto hashMarker = row.find(digestAttr, to);
    if (hashMarker == row.npos) continue;
    const auto hashStart = hashMarker + digestAttr.size();
    const auto hashEnd = row.find('"', hashStart);
    if (hashEnd == row.npos || hashEnd - hashStart != 64) continue;
    const auto hash = row.substr(hashStart, 64);
    if (hash.find_first_not_of("0123456789abcdefABCDEF") != hash.npos) continue;
    auto asset = json::Value::object();
    asset.set("name", std::string(name));
    asset.set("browser_download_url", "https://github.com" + path + std::string(name));
    asset.set("digest", "sha256:" + std::string(hash));
    assets.push(std::move(asset));
  }
  item.set("assets", std::move(assets));
  return LatestPackage(json::dump(item));
}

AppMode DetectAppMode(bool markerPresent, std::string_view readmeText, bool uninstallerPresent,
                      bool portableScripts, bool defaultInstallDir) {
  if (uninstallerPresent || defaultInstallDir) return AppMode::Installed;
  if (markerPresent) return AppMode::Portable;
  // Older portable builds had no marker: their README still names the app, and
  // the packaging scripts (START.cmd / TEST.cmd) only ship inside the archive.
  if (readmeText.find("Desktop Snow") != std::string_view::npos) return AppMode::Portable;
  if (portableScripts) return AppMode::Portable;
  return AppMode::Standalone;
}

const char* AppModeName(AppMode mode) {
  switch (mode) {
    case AppMode::Installed: return "installed";
    case AppMode::Portable: return "portable";
    case AppMode::Standalone: return "standalone";
  }
  return "unknown";
}

std::wstring StaleOldPathW(std::wstring_view exe, bool oldExists) {
  if (!oldExists) return {};
  return std::wstring(exe) + L".old";
}

UpdateAsset PickUpdateAssetByMode(AppMode mode, bool hasSetup, bool hasExe, bool hasZip) {
  if (mode != AppMode::Portable) {
    if (hasSetup) return UpdateAsset::Setup;
    if (hasExe) return UpdateAsset::Exe;
    return hasZip ? UpdateAsset::Zip : UpdateAsset::None;
  }
  return hasZip ? UpdateAsset::Zip : UpdateAsset::None;
}

std::string SetupUrlForTag(std::string_view tag) {
  std::string ver(tag);
  if (!ver.empty() && (ver[0] == 'v' || ver[0] == 'V')) ver.erase(0, 1);
  return "https://github.com/pusdy40k1337/desktop-snow/releases/download/" + std::string(tag) +
         "/DesktopSnow-Setup-" + ver + ".exe";
}

std::string AssetUrlForTag(std::string_view tag, bool exe) {
  const std::string base = "https://github.com/pusdy40k1337/desktop-snow/releases/download/" + std::string(tag) + "/";
  std::string ver(tag);
  if (!ver.empty() && (ver[0] == 'v' || ver[0] == 'V')) ver.erase(0, 1);
  if (exe) return base + "DesktopSnow-" + ver + "-win64.exe";
  return base + "DesktopSnow-" + ver + "-win64.zip";
}

std::wstring StartupCommand(std::wstring_view exe) {
  if (exe.empty() || exe.find_first_of(L"\"\r\n") != exe.npos || exe.find(L'\0') != exe.npos) return {};
  return L"\"" + std::wstring(exe) + L"\"";
}

bool InteractiveOption(AppMode mode, std::wstring_view option) {
  // These modes must never acquire network / startup-registry access, even
  // when testing an installed copy. Also recognize their --flag=value forms.
  const auto name = option.substr(0, option.find(L'='));
  for (const auto offline : {L"--test", L"--ci", L"--offline", L"--headless", L"--benchmark",
                             L"--instance", L"--harness", L"--frost-now", L"--frost-dpi", L"--render-frost", L"--render-yeti", L"--render-decor", L"--render-settings",
                             L"--diagnostics", L"--no-persist", L"--no-pause", L"--quit-after",
                             L"--telemetry", L"--trace-frames", L"--sync", L"--predict", L"--predictor",
                             L"--latch-margin", L"--apply-setup"})
    if (name == offline) return false;
  // Setup's post-install relaunch is a normal user session. External
  // standalone and portable test runners keep the old fail-closed default.
  return mode == AppMode::Installed || option == L"--update-relaunch" ||
         option == L"--log" || option == L"--debug" || option == L"--console" || option == L"--train-now";
}

void UpdateCheckSchedule::SetEnabled(bool enabled, uint64_t nowMs) {
  if (!enabled) dueMs_.reset();
  else if (!dueMs_) dueMs_ = nowMs + kStartupDelayMs;
}

std::optional<uint32_t> UpdateCheckSchedule::WaitMs(uint64_t nowMs) const {
  if (!dueMs_) return std::nullopt;
  return static_cast<uint32_t>(*dueMs_ > nowMs ? *dueMs_ - nowMs : 0);
}

bool UpdateCheckSchedule::TakeDue(uint64_t nowMs) {
  if (!dueMs_ || nowMs < *dueMs_) return false;
  dueMs_ = nowMs + kIntervalMs;
  return true;
}

bool UpdatePromptSession::IsAfterDeclined(const Release& release) const {
  if (declinedTag_.empty()) return true;
  if (release.tag == declinedTag_) return false;
  if (NumberGreater(release.tag, declinedTag_)) return true;
  if (!SameVersionNumber(release.tag, declinedTag_)) return false;
  // A different build of the same version is newer only if it was published later.
  if (!release.published.empty() && !declinedAt_.empty()) return release.published > declinedAt_;
  return NewerVersion(release.tag, declinedTag_);
}

bool UpdatePromptSession::ShouldOffer(const Release& release, bool manual) const {
  return manual || IsAfterDeclined(release);
}

void UpdatePromptSession::Decline(const Release& release) {
  if (!IsAfterDeclined(release)) return;
  declinedTag_ = release.tag;
  declinedAt_ = release.published;
}
}  // namespace snow
