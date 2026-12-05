#pragma once
#include "esphome/components/robopeak_display/robopeak_display.h"
#include <atomic>
#include <mutex>

namespace esphome::robopeak_mjpeg {
class Player : public Component {
 public:
  void attach(robopeak_display::RoboPeakDisplay *display);
  void set_url(unsigned slot, const std::string &url);
  void setup() override;
 protected:
  void toggle();
  const uint16_t *take();
  void run();
  void receive(const std::string &url, unsigned generation);
  std::mutex lock_;
  std::string urls_[2];
  unsigned slot_{};
  std::atomic<unsigned> generation_{0};
  uint16_t *front_{}, *pending_{}, *back_{};
  bool ready_{};
  uint8_t *jpeg_{};
};
}
