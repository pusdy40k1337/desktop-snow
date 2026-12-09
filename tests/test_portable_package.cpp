#include "../src/core/portable_package.h"
#include "test.h"

#include <vector>

using namespace snow;

TEST(portable_zip_allows_only_an_exact_current_or_legacy_root_layout) {
  const std::vector<std::string> published{"README.txt", "TEST.cmd", "DesktopSnow.exe", "START.cmd", "FULLSCREEN-CHECK.cmd"};
  CHECK(DetectPortablePackageLayout(published) == PortablePackageLayout::Current);
  const std::vector<std::string> legacy{"desktop-snow.portable", "README.md", "DesktopSnow.exe"};
  CHECK(DetectPortablePackageLayout(legacy) == PortablePackageLayout::Legacy);
  auto invalid = published;
  invalid.pop_back();
  CHECK(DetectPortablePackageLayout(invalid) == PortablePackageLayout::Invalid);
  invalid.push_back("DesktopSnow.exe");
  CHECK(DetectPortablePackageLayout(invalid) == PortablePackageLayout::Invalid);
  invalid.back() = "folder/FULLSCREEN-CHECK.cmd";
  CHECK(DetectPortablePackageLayout(invalid) == PortablePackageLayout::Invalid);
  invalid.back() = "../FULLSCREEN-CHECK.cmd";
  CHECK(DetectPortablePackageLayout(invalid) == PortablePackageLayout::Invalid);
  invalid.back() = "C:/FULLSCREEN-CHECK.cmd";
  CHECK(DetectPortablePackageLayout(invalid) == PortablePackageLayout::Invalid);
  invalid.back() = "fullscreen-check.cmd";
  CHECK(DetectPortablePackageLayout(invalid) == PortablePackageLayout::Invalid);
  invalid.back() = "desktop-snow.portable";
  CHECK(DetectPortablePackageLayout(invalid) == PortablePackageLayout::Invalid);
  invalid = legacy;
  invalid.push_back("START.cmd");
  CHECK(DetectPortablePackageLayout(invalid) == PortablePackageLayout::Invalid);
}
