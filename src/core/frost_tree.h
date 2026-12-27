#pragma once
#include <array>
#include <cstdint>

namespace snow {

// Straight RGBA from the authored PNG -> D2D premultiplied BGRA, exactly once.
std::array<uint8_t,4> TreePbgra(uint8_t r,uint8_t g,uint8_t b,uint8_t a);

}  // namespace snow
