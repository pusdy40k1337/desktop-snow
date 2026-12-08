#pragma once
#include "../core/updates.h"
#include <filesystem>

namespace snow::win {
// Only called from normal interactive launches. Network and extraction run
// on a worker. The UI starts the installer only after confirmation and staging.
Release CheckReleases();
std::filesystem::path StageRelease(const Release& release);
void LaunchInstaller(const std::filesystem::path& stage);
// Replaces the running DesktopSnow.exe with a verified package and restarts it:
// the running image is renamed to .old, the new file takes its place and a
// detached child starts. On failure the old file is put back. Returns only when
// something failed; on success the caller must leave the process (ExitProcess).
bool ApplySingleExeUpdate(const std::filesystem::path& staged, std::string* why);

}  // namespace snow::win
