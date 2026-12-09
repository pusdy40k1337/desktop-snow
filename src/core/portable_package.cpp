#include "portable_package.h"

#include <algorithm>

namespace snow {
namespace {

bool Matches(std::span<const std::string> actual, std::span<const std::string_view> expected) {
  if (actual.size() != expected.size()) return false;
  for (const auto name : expected)
    if (std::count(actual.begin(), actual.end(), name) != 1) return false;
  return true;
}

}  // namespace

PortablePackageLayout DetectPortablePackageLayout(std::span<const std::string> regularFiles) {
  if (Matches(regularFiles, kPortablePackageFiles)) return PortablePackageLayout::Current;
  if (Matches(regularFiles, kLegacyPortablePackageFiles)) return PortablePackageLayout::Legacy;
  return PortablePackageLayout::Invalid;
}

}  // namespace snow
