#pragma once
#include "esphome/components/robopeak_display/robopeak_display.h"
#include <atomic>
#include <mutex>

namespace esphome::robopeak_mjpeg {
class Player : public Component {
 public:
  void attach(robopeak_display::RoboPeakDisplay *display);
  void set_url(const std::string &url);
  // Older YAML used two slots. Keep the first URL during migration.
  void set_url(unsigned slot, const std::string &url) { if (slot == 0) set_url(url); }
  void setup() override;
  void loop() override;
 protected:
  void toggle();
  const uint16_t *take();
  void run();
  bool receive(const std::string &url, unsigned generation, bool live);
  std::mutex lock_;
  std::string url_;
  bool live_{true};
  bool badge_dirty_{true};
  std::atomic<bool> network_ready_{false};
  std::atomic<unsigned> generation_{0};
  uint16_t *front_{}, *pending_{}, *back_{};
  bool ready_{};
  uint8_t *jpeg_{};
};
}
