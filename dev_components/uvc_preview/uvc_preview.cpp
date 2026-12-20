#include "uvc_preview.h"
#include "esphome/core/helpers.h"
#include <JPEGDEC.h>
#include <algorithm>
#include <cstring>
#include <new>

namespace esphome::uvc_preview {

bool Preview::decode(uint8_t *data, size_t length) {
  if (this->decoder_ == nullptr) {
    auto *memory = RAMAllocator<JPEGDEC>(RAMAllocator<JPEGDEC>::PREFER_INTERNAL).allocate(1);
    if (!memory)
      return false;
    this->decoder_ = new (memory) JPEGDEC();
  }
  if (!this->pixels_)
    this->pixels_ = RAMAllocator<uint16_t>().allocate(WIDTH * HEIGHT);
  auto &jpeg = *this->decoder_;
  if (!this->pixels_ || !jpeg.openRAM(data, length, copy_block_))
    return false;
  jpeg.setPixelType(RGB565_LITTLE_ENDIAN);
  jpeg.setUserPointer(this);
  bool ok = jpeg.getWidth() == WIDTH * 4 && jpeg.getHeight() == HEIGHT * 4 &&
            jpeg.getJPEGType() != JPEG_MODE_PROGRESSIVE && jpeg.decode(0, 0, JPEG_SCALE_QUARTER);
  jpeg.close();
  return ok;
}

int Preview::copy_block_(jpeg_draw_tag *block) {
  auto *self = static_cast<Preview *>(block->pUser);
  int width = block->iWidthUsed > 0 ? block->iWidthUsed : block->iWidth;
  width = std::min<int>(width, WIDTH - block->x);
  if (width <= 0 || block->x < 0 || block->y < 0)
    return 0;
  for (int row = 0; row < block->iHeight && block->y + row < HEIGHT; ++row) {
    auto *dest = self->pixels_ + (block->y + row) * WIDTH + block->x;
    memcpy(dest, block->pPixels + row * block->iWidth, width * sizeof(uint16_t));
  }
  return 1;
}

void Preview::draw(display::Display &panel, int y) {
  for (int row = 0; row < HEIGHT; ++row) {
    for (int col = 0; col < WIDTH; ++col) {
      uint16_t pixel = this->pixels_[row * WIDTH + col];
      panel.draw_pixel_at(col + 3, y + 23 + row,
                          Color((pixel >> 8) & 0xf8, (pixel >> 3) & 0xfc, (pixel << 3) & 0xf8));
    }
  }
}

void Preview::countdown(display::Display &panel, int y, int seconds) {
  // Seven-segment digits avoid a font download.
  static constexpr uint8_t digits[] = {0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f};
  static constexpr int segments[][4] = {
      {4, 0, 24, 4}, {28, 4, 4, 24}, {28, 32, 4, 24}, {4, 56, 24, 4},
      {0, 32, 4, 24}, {0, 4, 4, 24}, {4, 28, 24, 4}};
  auto digit = [&](int x, int value) {
    for (int i = 0; i < 7; ++i) {
      const auto &s = segments[i];
      if (digits[value] & (1 << i))
        panel.filled_rectangle(x + s[0], y + 33 + s[1], s[2], s[3], Color(0, 180, 220));
    }
  };
  if (seconds == 10)
    digit(20, 1);
  digit(seconds == 10 ? 60 : 47, seconds % 10);
}

}  // namespace esphome::uvc_preview
