#include "test.h"
#include "../src/core/sha256.h"
#include "../src/core/updates.h"
#include "../src/core/settings.h"

using namespace snow;

TEST(update_versions_order_numeric_components_and_prereleases) {
  CHECK(NewerVersion("v1.10.0-pre", "1.9.9"));
  CHECK(NewerVersion("v1.2.36", "v1.2.36-pre"));
  CHECK(NewerVersion("1.2.36-pre.10", "v1.2.36-pre.2"));
  CHECK(!NewerVersion("v1.2.36-pre", "1.2.36-pre"));
  CHECK(!NewerVersion("v1.2.35-splat-pre", "1.2.36-pre"));
  CHECK(!NewerVersion("v1.2.36-pre", "1.2.36"));
  CHECK(!NewerVersion("v9.9.bad", "1.2.36"));
}

TEST(update_parses_latest_and_preview_list_and_rejects_foreign_assets) {
  const std::string item = R"({"tag_name":"v1.2.37-pre","prerelease":true,"assets":[{"name":"a.zip","browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.37-pre/a.zip","digest":"sha256:abc"}]})";
  auto r = LatestPackage(item);
  CHECK(r && r->tag == "v1.2.37-pre" && r->digest == "sha256:abc");
  CHECK(LatestPackage("[{}, " + item + "]").has_value());
  CHECK(!LatestPackage("{\"draft\":true," + item.substr(1)));
  CHECK(!LatestPackage("{bad"));
  auto bad = item;
  bad.replace(bad.find("github.com"), 10, "example.org");
  CHECK(!LatestPackage(bad));
}

TEST(update_falls_back_to_the_release_list_when_latest_is_missing) {
  const std::string bright = "sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  const std::string bdent = "sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
  const std::string list = R"([{"tag_name":"v1.2.37-pre","prerelease":true,"assets":[{"name":"DesktopSnow-1.2.37-pre-win64.zip","browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.37-pre/DesktopSnow-1.2.37-pre-win64.zip","digest":")" + bright +
                           R"("}]},{"tag_name":"v1.2.36-dent-pre","prerelease":true,"assets":[{"name":"DesktopSnow-1.2.36-dent-pre-win64.zip","browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.36-dent-pre/DesktopSnow-1.2.36-dent-pre-win64.zip","digest":")" + bdent + R"("}]}])";
  // GitHub answers 404 to /releases/latest when every release is a preview;
  // the list alone must still find the newest .zip release.
  const auto only = PickRelease("", list);
  CHECK(only && only->tag == "v1.2.37-pre" && only->digest == bright);
  // A stale stable release from /latest never beats the preview list.
  const std::string stable = R"({"tag_name":"v1.1.11","prerelease":false,"assets":[{"name":"DesktopSnow-portable-1.1.11.zip","browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.1.11/DesktopSnow-portable-1.1.11.zip","digest":"sha256:ccc"}]})";
  const auto merged = PickRelease(stable, list);
  CHECK(merged && merged->tag == "v1.2.37-pre");
  CHECK(!PickRelease("", "[{\"tag_name\":\"broken\",\"assets\":[]}]"));
}

TEST(update_digest_comes_from_the_asset_or_the_release_body) {
  const std::string hex = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
  const std::string url = "https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.37-pre/a.zip";
  // GitHub fills "digest" for every new asset: sha256:<64 hex>.
  auto fromAsset = LatestPackage(R"({"tag_name":"v1.2.37-pre","assets":[{"name":"a.zip","browser_download_url":")" +
                                  url + R"(","digest":"sha256:)" + hex + R"("}]})");
  CHECK(fromAsset && fromAsset->digest == "sha256:" + hex);
  // Older assets carry no digest: an optional SHA-256 line in the body counts.
  auto fromBody = LatestPackage(R"({"tag_name":"v1.2.37-pre","body":"sha256: )" + hex +
                                 R"(  DesktopSnow-1.2.37-pre-win64.zip","assets":[{"name":"a.zip","browser_download_url":")" +
                                 url + R"("}]})");
  CHECK(fromBody && fromBody->digest == "sha256:" + hex);
  // Neither: the release still resolves; staging then installs unverified.
  auto none = LatestPackage(R"({"tag_name":"v1.2.37-pre","assets":[{"name":"a.zip","browser_download_url":")" +
                               url + R"("}]})");
  CHECK(none && none->digest.empty());
}

TEST(update_same_number_rebuild_tags_are_a_new_build) {
  CHECK(SameVersionNumber("v1.2.37-dent-pre", "1.2.37-pre"));
  CHECK(SameVersionNumber("v1.2.36", "v1.2.36-pre"));
  CHECK(!SameVersionNumber("v1.2.36", "v1.2.37-pre"));
  CHECK(!SameVersionNumber("garbage", "v1.2.37-pre"));
  // GitHub really lists v1.2.36-pre before the later v1.2.36-dent-pre rebuild,
  // so equal numbers must be decided by publication time, never by position.
  const std::string list = R"json([
    {"tag_name":"v1.2.36-pre","published_at":"2026-12-08T08:32:45Z","assets":[{"name":"a.zip","browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.36-pre/a.zip"}]},
    {"tag_name":"v1.2.36-dent-pre","published_at":"2026-12-08T10:13:14Z","assets":[{"name":"b.zip","browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.36-dent-pre/b.zip"}]}
  ])json";
  const auto r = LatestPackage(list);
  CHECK(r && r->tag == "v1.2.36-dent-pre");
  // published_at falls back to created_at when the earlier field is absent.
  const std::string created = R"json([
    {"tag_name":"v1.2.37-pre","created_at":"2026-12-08T10:00:00Z","assets":[{"name":"a.zip","browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.37-pre/a.zip"}]},
    {"tag_name":"v1.2.37-dent-pre","created_at":"2026-12-08T11:00:00Z","assets":[{"name":"b.zip","browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.37-dent-pre/b.zip"}]}
  ])json";
  const auto c = LatestPackage(created);
  CHECK(c && c->tag == "v1.2.37-dent-pre");
}

TEST(update_errors_name_the_failed_stage_and_code) {
  CHECK(UpdateErrorText(UpdateStage::Check, "HTTP 403") == "Update check failed: HTTP 403");
  CHECK(UpdateErrorText(UpdateStage::Download, "HTTP 404") == "Download failed: HTTP 404");
  CHECK(UpdateErrorText(UpdateStage::Checksum, "Checksum mismatch: expected a, got b") ==
        "SHA-256 verification failed: Checksum mismatch: expected a, got b");
  CHECK(UpdateErrorText(UpdateStage::Extract, "Extraction failed") == "Extraction failed: Extraction failed");
  CHECK(UpdateErrorText(UpdateStage::Install, "helper exited with code 1") == "Install failed: helper exited with code 1");
  CHECK(!UpdateErrorText(UpdateStage::Check, "").empty());
  // No stage leaves an empty or code-less dialog line.
  for (auto stage : {UpdateStage::Check, UpdateStage::Download, UpdateStage::Checksum, UpdateStage::Extract,
                     UpdateStage::Install})
    CHECK(UpdateErrorText(stage, "HTTP 500").find("HTTP 500") != std::string::npos);
}

TEST(startup_command_and_offline_modes) {
  CHECK(StartupCommand(LR"(C:\Snow & Ice\DesktopSnow.exe)") == LR"("C:\Snow & Ice\DesktopSnow.exe")");
  CHECK(StartupCommand(L"bad\"path").empty());
  CHECK(InteractiveOption(AppMode::Standalone, L"--log"));
  CHECK(InteractiveOption(AppMode::Installed, L"--update-relaunch"));
  CHECK(InteractiveOption(AppMode::Installed, L"/RestartByRestartManager:offline-fixture"));
  CHECK(InteractiveOption(AppMode::Installed, L"--unknown-from-setup"));
  CHECK(!InteractiveOption(AppMode::Portable, L"--unknown-from-setup"));
  CHECK(!InteractiveOption(AppMode::Standalone, L"--unknown-external-test-mode"));
  for (auto flag : {L"--test", L"--ci", L"--offline", L"--headless", L"--benchmark", L"--instance", L"--harness",
                    L"--render-settings", L"--diagnostics", L"--no-persist", L"--quit-after", L"--apply-setup",
                    L"--trace-frames", L"--telemetry", L"--instance=offline"})
    for (auto mode : {AppMode::Installed, AppMode::Standalone, AppMode::Portable})
      CHECK(!InteractiveOption(mode, flag));
  AppState state, saved;
  CHECK(state.settings.autoUpdate);
  state.settings.autoUpdate = false;
  FromJson(ToJson(state), saved);
  CHECK(!saved.settings.autoUpdate);
}

TEST(update_rate_limited_statuses_fall_back_to_the_feed) {
  // 403 and 429 are rate limits; anything else is a real failure.
  CHECK(UpdateRateLimited(403));
  CHECK(UpdateRateLimited(429));
  CHECK(!UpdateRateLimited(404));
  CHECK(!UpdateRateLimited(500));

  const char* atom = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <title>Release notes from desktop-snow</title>
  <entry>
    <updated>2026-12-08T13:14:00Z</updated>
    <link rel="alternate" type="text/html" href="https://github.com/pusdy40k1337/desktop-snow/releases/tag/v1.2.41-pre"/>
    <title>Desktop Snow 1.2.41 preview</title>
  </entry>
  <entry>
    <updated>2026-12-08T12:51:25Z</updated>
    <link rel="alternate" type="text/html" href="https://github.com/pusdy40k1337/desktop-snow/releases/tag/v1.2.40-pre"/>
    <title>Desktop Snow 1.2.40 preview</title>
  </entry>
</feed>)xml";
  AtomRelease latest;
  CHECK(ParseAtomLatest(atom, &latest));
  CHECK(latest.tag == "v1.2.41-pre");  // the newest <updated> wins
  CHECK(latest.published == "2026-12-08T13:14:00Z");
  // The ZIP URL follows the asset naming convention of the tag.
  CHECK(AssetUrlForTag(latest.tag) ==
        "https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.41-pre/"
        "DesktopSnow-1.2.41-pre-win64.zip");
  // A feed with no entries names no version.
  AtomRelease none;
  CHECK(!ParseAtomLatest("<feed></feed>", &none));
  // The combined failure names the rate limit and the feed, not a bare status.
  const std::string text = UpdateErrorText(
      UpdateStage::Check,
      "GitHub API is rate limited (HTTP 403) and the release feed failed too: cannot connect");
  CHECK(text.find("rate limited") != std::string::npos);
  CHECK(text.find("HTTP 403") != std::string::npos);
  CHECK(text.find("release feed") != std::string::npos);
}

TEST(update_prefers_the_standalone_exe_asset) {
  const char* both = R"json([
    {"tag_name":"v1.2.44-pre","draft":false,"published_at":"2026-12-08T15:00:00Z",
     "assets":[
       {"name":"DesktopSnow-1.2.44-pre-win64.zip",
        "browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.44-pre/DesktopSnow-1.2.44-pre-win64.zip",
        "digest":"sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"},
       {"name":"DesktopSnow.exe",
        "browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.44-pre/DesktopSnow.exe",
        "digest":"sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"}
     ]}
  ])json";
  const auto exe = LatestPackage(both);
  CHECK(exe.has_value());
  CHECK(exe->exe);  // the single-file build wins over the archive
  CHECK(exe->url.ends_with("/v1.2.44-pre/DesktopSnow.exe"));
  CHECK(exe->digest == "sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
  // Releases published before the single-file build keep updating through the zip.
  const char* zipOnly = R"json([
    {"tag_name":"v1.2.43-pre","draft":false,"published_at":"2026-12-08T14:20:00Z",
     "assets":[
       {"name":"DesktopSnow-1.2.43-pre-win64.zip",
        "browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.43-pre/DesktopSnow-1.2.43-pre-win64.zip","digest":""}
     ]}
  ])json";
  const auto zip = LatestPackage(zipOnly);
  CHECK(zip.has_value());
  CHECK(!zip->exe);
  CHECK(zip->url.ends_with("/v1.2.43-pre/DesktopSnow-1.2.43-pre-win64.zip"));
  // Newer archive-only rebuild beats an older exe: the newest release always wins.
  const char* newestZip = R"json([
    {"tag_name":"v1.2.46-pre","draft":false,"published_at":"2026-12-09T09:00:00Z",
     "assets":[
       {"name":"DesktopSnow-1.2.46-pre-win64.zip",
        "browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.46-pre/DesktopSnow-1.2.46-pre-win64.zip","digest":""}
     ]}
  ])json";
  const auto pick = PickRelease(std::string{}, std::string(both));
  CHECK(pick.has_value() && pick->exe);
  const auto newer = PickRelease(std::string(newestZip), std::string(both));
  CHECK(newer.has_value() && !newer->exe && newer->tag == "v1.2.46-pre");
}

TEST(stable_setup_beats_zip_for_all_nonportable_modes) {
  const std::string base = "https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.3.0/";
  for (const std::string name : {"DesktopSnow-Setup-1.3.0.exe",
                                 "DesktopSnow-Setup-1.3.0-win64.exe",
                                 "DesktopSnow-Setup-1.3.0-UK.EXE"}) {
    const std::string json = R"({"tag_name":"v1.3.0","assets":[{"name":"DesktopSnow-1.3.0-win64.zip","browser_download_url":")" +
      base + R"(DesktopSnow-1.3.0-win64.zip"},{"name":")" + name + R"(","browser_download_url":")" + base + name + R"("}]})";
    const auto release = LatestPackage(json);
    CHECK(release && release->HasSetup() && release->HasZip());
    if (!release) continue;
    CHECK(release->setupUrl == base + name);
    for (auto mode : {AppMode::Installed, AppMode::Standalone})
      CHECK(PickUpdateAssetByMode(mode, release->HasSetup(), release->HasExe(), release->HasZip()) == UpdateAsset::Setup);
    CHECK(PickUpdateAssetByMode(AppMode::Portable, release->HasSetup(), release->HasExe(), release->HasZip()) ==
          UpdateAsset::Zip);
  }
}

TEST(rate_limited_release_asset_lookup_keeps_setup_and_per_asset_digest) {
  const AtomRelease feed{"v1.3.0", "2026-12-09T14:57:21Z"};
  const std::string html = R"html(
<li class="Box-row">
  <a href="/pusdy40k1337/desktop-snow/releases/download/v1.3.0/DesktopSnow-1.3.0-win64.zip">ZIP</a>
  <clipboard-copy value="sha256:4daa0674e54e8055334e406a29e1ce8dbea15ac29e83e7e59a22e11186d74475"/>
</li>
<li class="Box-row">
  <a href="/pusdy40k1337/desktop-snow/releases/download/v1.3.0/DesktopSnow-Setup-1.3.0.exe">Installer</a>
  <clipboard-copy value="sha256:10908a530e0af51074cb8f31d6dee6cc15dbae7f456a654673dad4bc83f0db44"/>
</li>
<li class="Box-row">
  <a href="/pusdy40k1337/desktop-snow/releases/download/v1.3.0/DesktopSnow-Setup-1.3.0-unsigned.exe">No digest</a>
</li>
)html";
  const auto release = ParseExpandedReleaseAssets(feed, html);
  CHECK(release && release->HasSetup() && release->HasZip());
  if (!release) return;
  CHECK(release->setupUrl == SetupUrlForTag(feed.tag));
  CHECK(release->setupDigest == "sha256:10908a530e0af51074cb8f31d6dee6cc15dbae7f456a654673dad4bc83f0db44");
  CHECK(release->zipDigest == "sha256:4daa0674e54e8055334e406a29e1ce8dbea15ac29e83e7e59a22e11186d74475");
  CHECK(!ParseExpandedReleaseAssets({"v1.3.1", ""}, html));
  CHECK(!ParseExpandedReleaseAssets(feed, R"html(
<li class="Box-row">
  <a href="/pusdy40k1337/desktop-snow/releases/download/v1.3.0/DesktopSnow-Setup-1.3.0.exe">No digest</a>
</li>
<li class="Box-row"><clipboard-copy value="sha256:10908a530e0af51074cb8f31d6dee6cc15dbae7f456a654673dad4bc83f0db44"/></li>
)html"));
}

TEST(app_mode_and_both_assets_follow_the_shipment) {
  // The archive with its marker file is the portable edition.
  CHECK(DetectAppMode(true, "") == AppMode::Portable);
  // Older portable builds had no marker; their README names the app.
  CHECK(DetectAppMode(false, "# Desktop Snow\nSnow on your desktop.") == AppMode::Portable);
  CHECK(DetectAppMode(false, "") == AppMode::Standalone);
  CHECK(DetectAppMode(false, "some other readme") == AppMode::Standalone);
  // Packaging scripts mark a portable copy; an installed build (unins000.exe)
  // is never portable, whatever lies beside it.
  CHECK(DetectAppMode(false, "", false, true) == AppMode::Portable);
  CHECK(DetectAppMode(true, "Desktop Snow", true, true) == AppMode::Installed);
  CHECK(DetectAppMode(false, "", true, false) == AppMode::Installed);
  CHECK(DetectAppMode(true, "", false, false, true) == AppMode::Installed);
  // Both asset URLs follow the release naming convention.
  CHECK(AssetUrlForTag("v1.2.45-pre", true) ==
        "https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.45-pre/"
        "DesktopSnow-1.2.45-pre-win64.exe");
  CHECK(AssetUrlForTag("v1.2.45-pre", false) ==
        "https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.45-pre/"
        "DesktopSnow-1.2.45-pre-win64.zip");
  // The stale file of a single-file update is <exe>.old, and only when it exists.
  CHECK(snow::StaleOldPathW(L"C:\\Apps\\DesktopSnow.exe", true) == L"C:\\Apps\\DesktopSnow.exe.old");
  CHECK(snow::StaleOldPathW(L"C:\\Apps\\DesktopSnow.exe", false).empty());
  // A release with both assets offers both; the exe stays the default choice.
  const char* both = R"json([
    {"tag_name":"v1.2.45-pre","draft":false,"published_at":"2026-12-08T16:00:00Z",
     "assets":[
       {"name":"DesktopSnow.exe",
        "browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.45-pre/DesktopSnow.exe",
        "digest":"sha256:cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"},
       {"name":"DesktopSnow-1.2.45-pre-win64.zip",
        "browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.45-pre/DesktopSnow-1.2.45-pre-win64.zip",
        "digest":"sha256:dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd"}
     ]}
  ])json";
  const auto r = LatestPackage(both);
  CHECK(r.has_value());
  CHECK(r->HasExe() && r->exe && r->url.ends_with("/DesktopSnow.exe"));
  CHECK(r->HasZip() && r->zipUrl.ends_with("/DesktopSnow-1.2.45-pre-win64.zip"));
  CHECK(r->zipDigest == "sha256:dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd");
}

TEST(update_digest_is_verified_by_the_core_sha256) {
  // Known test vectors, so a corrupted download can never pass the check.
  CHECK(Sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK(Sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(Sha256Hex("The quick brown fox jumps over the lazy dog") ==
        "d7a8fbb307d7809469ca9abcb0082e4f8d5651e46d3cdb762d02d0bf37c9e592");
  // GitHub publishes lowercase; comparison stays case-insensitive.
  CHECK(SameHex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
                "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD"));
  CHECK(!SameHex("ba7816bf", "ba7816be"));
  CHECK(!SameHex("ba7816bf", "b"));
}

TEST(update_asset_follows_the_distribution_mode) {
  // A standalone install takes the Setup installer when the release has one:
  // CloseApplications/RestartApplications deal with the running copy.
  CHECK(PickUpdateAssetByMode(AppMode::Standalone, true, true, true) == UpdateAsset::Setup);
  CHECK(PickUpdateAssetByMode(AppMode::Installed, true, true, true) == UpdateAsset::Setup);
  CHECK(PickUpdateAssetByMode(AppMode::Standalone, true, false, false) == UpdateAsset::Setup);
  // Without a setup the single-file exe wins; the archive is the last resort.
  CHECK(PickUpdateAssetByMode(AppMode::Standalone, false, true, true) == UpdateAsset::Exe);
  CHECK(PickUpdateAssetByMode(AppMode::Standalone, false, true, false) == UpdateAsset::Exe);
  CHECK(PickUpdateAssetByMode(AppMode::Standalone, false, false, true) == UpdateAsset::Zip);
  // Portable never migrates to a Setup install or silently loses its layout.
  CHECK(PickUpdateAssetByMode(AppMode::Portable, true, true, true) == UpdateAsset::Zip);
  CHECK(PickUpdateAssetByMode(AppMode::Portable, true, false, true) == UpdateAsset::Zip);
  CHECK(PickUpdateAssetByMode(AppMode::Portable, true, true, false) == UpdateAsset::None);
  CHECK(PickUpdateAssetByMode(AppMode::Portable, true, false, false) == UpdateAsset::None);
  CHECK(PickUpdateAssetByMode(AppMode::Standalone, false, false, false) == UpdateAsset::None);
  // A release that names the exe DesktopSnow-<version>-win64.exe is still a
  // single-file release, not an archive.
  const char* versioned = R"json([
    {"tag_name":"v1.2.47-pre","draft":false,"published_at":"2026-12-08T18:00:00Z",
     "assets":[
       {"name":"DesktopSnow-1.2.47-pre-win64.exe",
        "browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.47-pre/DesktopSnow-1.2.47-pre-win64.exe",
        "digest":"sha256:eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee"},
       {"name":"DesktopSnow-1.2.47-pre-win64.zip",
        "browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.47-pre/DesktopSnow-1.2.47-pre-win64.zip",
        "digest":"sha256:ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"}
     ]}
  ])json";
  const auto r = LatestPackage(versioned);
  CHECK(r.has_value());
  CHECK(r->HasExe() && r->url.ends_with("/DesktopSnow-1.2.47-pre-win64.exe"));
  CHECK(r->HasZip() && r->zipUrl.ends_with("/DesktopSnow-1.2.47-pre-win64.zip"));
}

TEST(update_prefers_the_setup_installer_asset) {
  // The setup installer is the primary distribution: a release carrying it is
  // picked with HasSetup(), the versioned name resolved from the tag.
  const char* json = R"json([
    {"tag_name":"v1.2.49-pre","draft":false,"published_at":"2026-12-08T20:00:00Z",
     "assets":[
       {"name":"DesktopSnow-Setup-1.2.49-pre.exe",
        "browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.49-pre/DesktopSnow-Setup-1.2.49-pre.exe",
        "digest":"sha256:1111111111111111111111111111111111111111111111111111111111111111"},
       {"name":"DesktopSnow-1.2.49-pre-win64.zip",
        "browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.49-pre/DesktopSnow-1.2.49-pre-win64.zip",
        "digest":"sha256:2222222222222222222222222222222222222222222222222222222222222222"}
     ]}
  ])json";
  const auto r = LatestPackage(json);
  CHECK(r.has_value());
  CHECK(r->HasSetup());
  CHECK(r->url.ends_with("/DesktopSnow-Setup-1.2.49-pre.exe"));
  CHECK(r->digest == "sha256:1111111111111111111111111111111111111111111111111111111111111111");
  CHECK(r->HasZip() && r->zipUrl.ends_with("/DesktopSnow-1.2.49-pre-win64.zip"));
  CHECK(!r->HasExe());
  CHECK(SetupUrlForTag("v1.2.49-pre") ==
        "https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.49-pre/"
        "DesktopSnow-Setup-1.2.49-pre.exe");
  // A plain exe-only release still updates: setup falls back to the exe asset.
  const char* exeOnly = R"json([
    {"tag_name":"v1.2.50-pre","draft":false,"published_at":"2026-12-09T09:00:00Z",
     "assets":[
       {"name":"DesktopSnow.exe",
        "browser_download_url":"https://github.com/pusdy40k1337/desktop-snow/releases/download/v1.2.50-pre/DesktopSnow.exe","digest":""}
     ]}
  ])json";
  const auto e = LatestPackage(exeOnly);
  CHECK(e.has_value() && !e->HasSetup() && e->HasExe());
}

TEST(auto_update_schedule_checks_at_startup_then_every_thirty_minutes) {
  UpdateCheckSchedule checks;
  constexpr uint64_t start = 10000;
  constexpr uint64_t first = start + 4000;
  constexpr uint64_t second = first + 30 * 60 * 1000;
  CHECK(!checks.WaitMs(start));
  CHECK(!checks.TakeDue(second));
  checks.SetEnabled(true, start);
  CHECK(checks.WaitMs(start) == 4000);
  CHECK(!checks.TakeDue(first - 1));
  CHECK(checks.TakeDue(first));
  CHECK(checks.WaitMs(first) == 30u * 60u * 1000u);
  CHECK(!checks.TakeDue(first));
  CHECK(!checks.TakeDue(second - 1));
  CHECK(checks.TakeDue(second));
  checks.SetEnabled(false, second);
  CHECK(!checks.WaitMs(second));
  CHECK(!checks.TakeDue(second + 2 * UpdateCheckSchedule::kIntervalMs));
  checks.SetEnabled(true, second);
  CHECK(checks.TakeDue(second + 4000));
  const uint64_t afterSleep = second + 8 * UpdateCheckSchedule::kIntervalMs;
  CHECK(checks.TakeDue(afterSleep));
  CHECK(!checks.TakeDue(afterSleep));
  CHECK(checks.WaitMs(afterSleep) == UpdateCheckSchedule::kIntervalMs);
}

TEST(auto_update_decline_filters_background_prompts_but_never_manual_checks) {
  const auto candidate = [](const char* tag, const char* published) {
    Release result;
    result.tag = tag;
    result.published = published;
    return result;
  };
  const auto v56 = candidate("v1.2.56-pre", "2026-12-09T14:00:00Z");
  const auto rebuild = candidate("v1.2.56-fix-pre", "2026-12-09T15:00:00Z");
  const auto newer = candidate("v1.2.57-pre", "2026-12-10T14:00:00Z");
  UpdatePromptSession session;
  CHECK(session.ShouldOffer(v56, false));
  session.Decline(v56);
  CHECK(!session.ShouldOffer(v56, false));
  CHECK(session.ShouldOffer(v56, true));
  CHECK(session.ShouldOffer(newer, false));
  CHECK(session.ShouldOffer(rebuild, false));
  session.Decline(rebuild);
  CHECK(!session.ShouldOffer(v56, false));
  session.Decline(v56);  // A manual refusal for an older tag cannot reset the gate.
  CHECK(!session.ShouldOffer(rebuild, false));
  CHECK(UpdatePromptSession{}.ShouldOffer(v56, false));  // new process
}
