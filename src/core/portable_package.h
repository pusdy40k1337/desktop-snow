#pragma once
#include <array>
#include <span>
#include <string>
#include <string_view>

namespace snow {

// Keep published ZIPs predictable; these are regular files at the root.
inline constexpr std::array<std::string_view, 5> kPortablePackageFiles{
    "DesktopSnow.exe", "START.cmd", "TEST.cmd", "FULLSCREEN-CHECK.cmd", "README.txt"};
inline constexpr std::array<std::string_view, 3> kLegacyPortablePackageFiles{
    "DesktopSnow.exe", "README.md", "desktop-snow.portable"};

enum class PortablePackageLayout { Invalid, Current, Legacy };
PortablePackageLayout DetectPortablePackageLayout(std::span<const std::string> regularFiles);

}  // namespace snow
