#pragma once

#include "esphome/components/image/image.h"
#include "esphome/core/component.h"
#include "usb/usb_host.h"
#include <vector>

namespace esphome::robopeak_display {

class RoboPeakDisplay : public Component {
 public:
  void add_frame(image::Image *frame) { frames_.push_back(frame); }
  void set_interval_ms(uint32_t ms) { interval_ = ms; }
  void setup() override;
  void loop() override;

 protected:
  static void library_task_(void *);
  static void client_event_(const usb_host_client_event_msg_t *, void *);
  static void transfer_done_(usb_transfer_t *);
  void open_(uint8_t address);
  void send_chunk_();
  void retry_frame_();

  std::vector<image::Image *> frames_;
  usb_host_client_handle_t client_{};
  usb_device_handle_t device_{};
  usb_transfer_t *transfer_{};
  uint8_t pending_address_{}, endpoint_{}, interface_{}, packet_size_{};
  bool disconnected_{}, in_flight_{};
  size_t frame_{}, byte_offset_{};
  uint32_t interval_{1000}, next_frame_{};
};
}  // namespace esphome::robopeak_display
