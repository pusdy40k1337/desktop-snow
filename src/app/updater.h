#pragma once
#include "../core/updates.h"
#include <filesystem>

namespace snow::win {
// Only called from normal interactive launches. Network and extraction run
// on a worker. The UI starts the installer only after confirmation and staging.
Release CheckReleases();
std::filesystem::path StageRelease(const Release& release);
void LaunchInstaller(const std::filesystem::path& stage);
// Launches a staged Setup installer; the caller then shuts down normally.
void LaunchSetupUpdate(const std::filesystem::path& setup);

}  // namespace snow::win
