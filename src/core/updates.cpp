#include "updates.h"
#include "json.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <vector>

namespace snow {
namespace {
struct Version {
  std::array<unsigned, 3> number{};
  std::vector<std::string_view> suffix;
};

bool Digits(std::string_view s) {
  return !s.empty() && s.find_first_not_of("0123456789") == s.npos;
}

std::optional<Version> Parse(std::string_view s) {
  if (s.starts_with('v')) s.remove_prefix(1);
  Version v;
  for (int i = 0; i < 3; ++i) {
    if (s.empty()) return {};
    auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v.number[i]);
    if (ec != std::errc{}) return {};
    s.remove_prefix(end - s.data());
    if (i < 2) {
      if (!s.starts_with('.')) return {};
      s.remove_prefix(1);
    }
  }
  if (s.empty()) return v;
  if (!s.starts_with('-')) return {};
  do {
    s.remove_prefix(1);
    const auto id = s.substr(0, s.find('.'));
    if (id.empty() || id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") != id.npos)
      return {};
    v.suffix.push_back(id);
    s.remove_prefix(id.size());
  } while (!s.empty());
  return v;
}
}  // namespace

bool NewerVersion(std::string_view candidate, std::string_view current) {
  const auto a = Parse(candidate), b = Parse(current);
  if (!a || !b) return false;
  if (a->number != b->number) return a->number > b->number;
  if (a->suffix.empty() != b->suffix.empty()) return a->suffix.empty();
  for (size_t i = 0; i < std::min(a->suffix.size(), b->suffix.size()); ++i) {
    const auto x = a->suffix[i], y = b->suffix[i];
    if (x == y) continue;
    if (Digits(x) != Digits(y)) return !Digits(x);
    if (Digits(x) && x.size() != y.size()) return x.size() > y.size();
    return x > y;
  }
  return a->suffix.size() > b->suffix.size();
}

std::optional<Release> LatestPackage(std::string_view text) {
  json::Value root;
  if (!json::parse(text, root)) return {};
  std::optional<Release> best;
  auto inspect = [&](const json::Value& item) {
    const auto tag = item["tag_name"].asString();
    if (item["draft"].asBool() || !Parse(tag) || (best && !NewerVersion(tag, best->tag))) return;
    const auto prefix = "https://github.com/pusdy40k1337/desktop-snow/releases/download/" + tag + "/";
    for (const auto& asset : item["assets"].elements()) {
      const auto name = asset["name"].asString(), url = asset["browser_download_url"].asString();
      if (!name.ends_with(".zip") || name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != name.npos ||
          url != prefix + name) continue;
      best = Release{tag, url, asset["digest"].asString()};
      if (name.find("win64") != name.npos) break;
    }
  };
  if (root.isArray()) {
    for (const auto& item : root.elements()) inspect(item);
  } else inspect(root);
  return best;
}

std::wstring StartupCommand(std::wstring_view exe) {
  if (exe.empty() || exe.find_first_of(L"\"\r\n") != exe.npos || exe.find(L'\0') != exe.npos) return {};
  return L"\"" + std::wstring(exe) + L"\"";
}

bool InteractiveOption(std::wstring_view option) {
  // Unknown flags fail closed, including future test and headless modes.
  return option == L"--log" || option == L"--debug" || option == L"--console" || option == L"--train-now";
}
}  // namespace snow
