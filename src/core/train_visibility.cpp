#include "train_visibility.h"

#include <algorithm>
#include <functional>

namespace snow {

bool IsTrainOccluderClass(std::string_view className) {
  const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
  const auto matches = [&](std::string_view name, std::string_view excluded) {
    return std::ranges::equal(name, excluded, std::equal_to{}, lower);
  };
  if (matches(className.substr(0, std::string_view("desktopsnowoverlay.").size()), "desktopsnowoverlay."))
    return false;
  constexpr std::string_view excluded[] = {
      "progman", "workerw", "shell_traywnd", "shell_secondarytraywnd", "tasklistthumbnailwnd", "tooltips_class32"};
  return std::ranges::none_of(excluded, [&](std::string_view name) { return matches(className, name); });
}

std::vector<RectI> VisibleTrainRects(RectI strip, std::span<const TrainWindow> windows) {
  std::vector<RectI> out;
  if (strip.empty()) return out;
  for (const TrainWindow& window : windows) {
    if (!window.visible || window.iconic || window.cloaked.value_or(true) ||
        !IsTrainOccluderClass(window.className))
      continue;
    const RectI overlap = strip.intersect(window.bounds);
    if (!overlap.empty()) out.push_back(overlap);
  }
  return out;
}

std::vector<HorizontalInterval> VisibleTrainIntervals(RectI strip, std::span<const TrainWindow> windows) {
  if (strip.empty()) return {};
  std::vector<HorizontalInterval> covered;
  for (const TrainWindow& window : windows) {
    if (!window.visible || window.iconic || window.cloaked.value_or(true) ||
        !IsTrainOccluderClass(window.className)) continue;
    const RectI overlap = strip.intersect(window.bounds);
    if (!overlap.empty()) covered.push_back({overlap.left, overlap.right});
  }
  std::sort(covered.begin(), covered.end(),
            [](HorizontalInterval a, HorizontalInterval b) { return a.left < b.left; });

  std::vector<HorizontalInterval> visible;
  int left = strip.left;
  for (const auto& interval : covered) {
    if (interval.left > left) visible.push_back({left, interval.left});
    left = std::max(left, interval.right);
  }
  if (left < strip.right) visible.push_back({left, strip.right});
  return visible;
}

}  // namespace snow
