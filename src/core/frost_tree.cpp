#include "frost_tree.h"

namespace snow {

std::array<uint8_t,4> TreePbgra(uint8_t r,uint8_t g,uint8_t b,uint8_t a) {
  return {uint8_t((b*a+127)/255),uint8_t((g*a+127)/255),uint8_t((r*a+127)/255),a};
}

}  // namespace snow
