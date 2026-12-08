#pragma once
#include <string>
#include <string_view>

namespace snow {
// SHA-256 of the bytes, lowercase hex. The update path verifies a downloaded
// package against the release digest natively, so the single-file swap never
// needs a helper script.
std::string Sha256Hex(std::string_view bytes);
// Case-insensitive hex comparison (GitHub publishes lowercase digests).
bool SameHex(std::string_view a, std::string_view b);
}  // namespace snow
