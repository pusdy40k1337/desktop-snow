#include "train_visibility.h"

#include <algorithm>

namespace snow {

bool IsTrainOccluderClass(std::string_view className) {
  return className != "Progman" && className != "WorkerW" && className != "Shell_TrayWnd";
}

std::vector<HorizontalInterval> VisibleTrainIntervals(RectI strip, std::span<const RectI> windows) {
  if (strip.empty()) return {};
  std::vector<HorizontalInterval> covered;
  for (const RectI& window : windows) {
    const RectI overlap = strip.intersect(window);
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
