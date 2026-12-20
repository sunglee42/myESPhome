#pragma once

#include "esphome/components/display/display.h"

class JPEGDEC;
struct jpeg_draw_tag;

namespace esphome::uvc_preview {

class Preview {
 public:
  bool decode(uint8_t *data, size_t length);
  void draw(display::Display &panel, int y);
  void countdown(display::Display &panel, int y, int seconds);

 protected:
  static int copy_block_(jpeg_draw_tag *block);
  // Quarter-scale 480x320 MJPEG, centered in the 126x126 viewport.
  static constexpr int WIDTH = 120;
  static constexpr int HEIGHT = 80;
  JPEGDEC *decoder_{nullptr};
  uint16_t *pixels_{nullptr};
};

}  // namespace esphome::uvc_preview
