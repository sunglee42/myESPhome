#pragma once
#include "esphome/core/component.h"

namespace esphome::image_dither {
class Dither : public Component {
 public:
  void setup() override {
    // Pixel centers for 480x320 -> 450x300, then trim 25 on each side.
    for (int x = 0; x < 200; ++x) {
      int source = (2 * (x + 25) + 1) * 480 / 900;
      offsets_[x] = 2 * source + 1;
      offsets_[399 - x] = 2 * (479 - source) + 1;
    }
    for (int y = 0; y < 150; ++y) {
      rows_[y] = (2 * y + 1) * 320 / 600;
      rows_[299 - y] = 319 - rows_[y];
    }
  }

  // Cb Y0 Cr Y1 input. Output is row-major, MSB first, white = 1.
  void render(const uint8_t *src, uint8_t *packed, uint8_t *gray) const {
    static constexpr uint8_t BAYER[8][8] = {
        {0,48,12,60,3,51,15,63}, {32,16,44,28,35,19,47,31},
        {8,56,4,52,11,59,7,55}, {40,24,36,20,43,27,39,23},
        {2,50,14,62,1,49,13,61}, {34,18,46,30,33,17,45,29},
        {10,58,6,54,9,57,5,53}, {42,26,38,22,41,25,37,21}};
    for (int y = 0; y < 300; ++y) {
      const auto *row = src + rows_[y] * 960;
      for (int x = 0; x < 400; x += 8) {
        uint8_t byte = 0;
        for (int bit = 0; bit < 8; ++bit) {
          bool white = row[offsets_[x + bit]] >= 4 * BAYER[y % 8][bit] + 2;
          byte = (byte << 1) | white;
          if (gray)
            *gray++ = white ? 255 : 0;
        }
        *packed++ = byte;
      }
    }
  }
 protected:
  uint16_t offsets_[400], rows_[300];
};
}
