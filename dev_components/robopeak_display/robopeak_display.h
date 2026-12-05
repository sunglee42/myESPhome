#pragma once

#include "esphome/components/image/image.h"
#include "esphome/core/component.h"
#include "usb/usb_host.h"
#include "esphome/core/helpers.h"
#include <vector>
#include <functional>

namespace esphome::robopeak_display {

class RoboPeakDisplay : public Component {
 public:
  void add_frame(image::Image *frame) { frames_.push_back(frame); }
  void set_interval_ms(uint32_t ms) { interval_ = ms; }
  void add_photo(image::Image *photo) { photos_.push_back(photo); }
  void set_touch_preview(bool enabled) { touch_enabled_ = enabled; }
  void set_stream(std::function<const uint16_t *()> take, std::function<void()> toggle) {
    take_frame_ = std::move(take);
    toggle_stream_ = std::move(toggle);
    touch_enabled_ = true;
  }
  void setup() override;
  void loop() override;

 protected:
  static void library_task_(void *);
  static void client_event_(const usb_host_client_event_msg_t *, void *);
  static void transfer_done_(usb_transfer_t *);
  void configure_touch_(const usb_config_desc_t *config);
  static void touch_done_(usb_transfer_t *transfer);
  usb_transfer_t *touch_{};
  bool touch_enabled_{}, touch_busy_{}, pressed_{}, preview_{}, redraw_{};
  std::vector<image::Image *> photos_;
  unsigned photo_index_{};
  Color selected_{};
  uint32_t next_poll_{};
  void open_(uint8_t address);
  void send_chunk_();
  void retry_frame_();

  std::function<const uint16_t *()> take_frame_;
  std::function<void()> toggle_stream_;
  const uint16_t *stream_pixels_{};
  std::vector<image::Image *> frames_;
  usb_host_client_handle_t client_{};
  usb_device_handle_t device_{};
  usb_transfer_t *transfer_{};
  uint8_t pending_address_{}, endpoint_{}, interface_{}, packet_size_{};
  bool disconnected_{}, in_flight_{};
  size_t frame_{}, byte_offset_{};
  HighFrequencyLoopRequester fast_loop_;
  uint16_t pixel_word_{};
  uint32_t frame_start_{};
  uint32_t interval_{1000}, next_frame_{};
};
}  // namespace esphome::robopeak_display
