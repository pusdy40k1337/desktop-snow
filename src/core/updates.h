#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace snow {
struct Release {
  std::string tag, url, digest;
};
bool NewerVersion(std::string_view candidate, std::string_view current);
std::optional<Release> LatestPackage(std::string_view jsonText);
std::wstring StartupCommand(std::wstring_view exe);
bool InteractiveOption(std::wstring_view option);
}  // namespace snow
