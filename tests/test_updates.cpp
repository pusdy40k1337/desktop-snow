#include "test.h"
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

TEST(startup_command_and_offline_modes) {
  CHECK(StartupCommand(LR"(C:\Snow & Ice\DesktopSnow.exe)") == LR"("C:\Snow & Ice\DesktopSnow.exe")");
  CHECK(StartupCommand(L"bad\"path").empty());
  CHECK(InteractiveOption(L"--log"));
  for (auto flag : {L"--test", L"--ci", L"--headless", L"--benchmark", L"--instance", L"--harness",
                    L"--render-settings", L"--diagnostics", L"--no-persist", L"--quit-after"})
    CHECK(!InteractiveOption(flag));
  AppState state, saved;
  CHECK(state.settings.autoUpdate);
  state.settings.autoUpdate = false;
  FromJson(ToJson(state), saved);
  CHECK(!saved.settings.autoUpdate);
}
