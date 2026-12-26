#pragma once
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include <lwip/sockets.h>
#include "esp_heap_caps.h"
#include "esphome/core/helpers.h"
#include <cstring>

namespace esphome::binary_image_receiver {
class Receiver : public Component {
 public:
  void set_port(uint16_t port) { address_.sin_port = htons(port); }
  void set_host(const char *ip) {
    address_.sin_family = AF_INET;
    address_.sin_addr.s_addr = inet_addr(ip);
  }
  bool needs_update() const { return fresh_; }
  // Compare with the last drawn frame, not the previous TCP frame (frames may be skipped).
  template<typename Draw>
  void draw_changes(Draw draw) {
    if (!cache_attempted_) {
      cache_attempted_ = true;
      displayed_ = RAMAllocator<uint8_t>().allocate(15000);
    }
    const auto *src = frames_[!writing_];
    for (int y = 0; y < 300; ++y) {
      for (int x = 0; x < 400; x += 8) {
        const int i = y * 50 + (x >> 3);
        const uint8_t pixels = valid_ ? src[i] : 0;
        unsigned changed = cached_ ? (pixels ^ displayed_[i]) : 255;
        while (changed) {
          const unsigned bit = __builtin_ctz(changed);
          draw(x + 7 - bit, y, !(pixels & (1U << bit)));
          changed &= changed - 1;
        }
      }
    }
    if (displayed_) {
      if (valid_) memcpy(displayed_, src, 15000);
      else memset(displayed_, 0, 15000);
      cached_ = true;
    }
  }
  void record_render(uint32_t us) { render_us_ = us; }
  void record_update(uint32_t us) {
    if (valid_ && fresh_) {
      ++drawn_;
      render_total_ += render_us_;
      update_total_ += us;
    }
    fresh_ = false;
  }
  // Compatibility with the previous periodically refreshed display YAML.
  void record_draw() { record_update(0); }
  bool pixel(int x, int y) const {
    if (!valid_ || x < 0 || x >= 400 || y < 0 || y >= 300) return false;
    return frames_[!writing_][50 * y + x / 8] & (128 >> (x % 8));
  }
  void loop() override {
    const auto now = millis();
    const uint32_t elapsed = now - since_;
    if (elapsed >= 5000) {
      const float ms = drawn_ ? 0.001f / drawn_ : 0;
      ESP_LOGI("rlcd", "FPS received=%.1f drawn=%.1f | avg ms draw=%.1f update=%.1f | internal free=%u min=%u",
               received_ * 1000.0f / elapsed, drawn_ * 1000.0f / elapsed,
               render_total_ * ms, update_total_ * ms,
               (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
               (unsigned) heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
      since_ = now;
      received_ = drawn_ = render_total_ = update_total_ = 0;
    }
    if (fd_ < 0) {
      if (now - progress_ < 1000) return;
      progress_ = now;
      fd_ = lwip_socket(AF_INET, SOCK_STREAM, 0);
      if (fd_ < 0) return;
      if (lwip_fcntl(fd_, F_SETFL, O_NONBLOCK) < 0) return disconnect_();
      if (lwip_connect(fd_, (sockaddr *)&address_, sizeof(address_)) && errno != EINPROGRESS)
        return disconnect_();
      connecting_ = true;
    }
    if (now - progress_ > 4000) return disconnect_();
    if (connecting_) {
      fd_set writable;
      FD_ZERO(&writable);
      FD_SET(fd_, &writable);
      timeval timeout{};
      if (lwip_select(fd_ + 1, nullptr, &writable, nullptr, &timeout) <= 0) return;
      int error = 0;
      socklen_t len = sizeof(error);
      if (lwip_getsockopt(fd_, SOL_SOCKET, SO_ERROR, &error, &len) || error) return disconnect_();
      connecting_ = false;
    }
    // Drain available chunks without blocking or starving other components.
    for (int i = 0; i < 24; ++i) {
      int n = lwip_recv(fd_, frames_[writing_] + used_, 15000 - used_, MSG_DONTWAIT);
      if (n <= 0) {
        if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) disconnect_();
        break;
      }
      progress_ = now;
      used_ += n;
      if (used_ == 15000) {
        writing_ = !writing_;
        ++received_;
        fresh_ = valid_ = true;
        used_ = 0;
      }
    }
  }
 protected:
  void disconnect_() {
    lwip_close(fd_);
    fd_ = -1;
    used_ = 0;
    fresh_ = true;  // Clear a stale picture once.
    valid_ = false;
    progress_ = millis();
  }
  sockaddr_in address_{};
  int fd_{-1};
  bool writing_{false}, valid_{false}, connecting_{false};
  uint32_t since_{0}, received_{0}, drawn_{0};
  uint32_t render_us_{0}, render_total_{0}, update_total_{0};
  bool fresh_{true};
  size_t used_{0};
  uint32_t progress_{0};
  bool cache_attempted_{false}, cached_{false};
  uint8_t *displayed_{};
  uint8_t frames_[2][15000];
};
}
