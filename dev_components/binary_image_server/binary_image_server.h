#pragma once
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/components/network/util.h"
#include <lwip/sockets.h>
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include <atomic>
#include <cstring>

namespace esphome::binary_image_server {
// One persistent TCP stream. Each frame is exactly 300 rows of 50 bytes.
class Server : public Component {
 public:
  void set_port(uint16_t port) { port_ = port; }
  uint32_t sent_frames() const { return sent_frames_; }
  void setup() override {
    frames_ = RAMAllocator<uint8_t>().allocate(2 * FRAME_BYTES);
    if (!frames_) {
      ESP_LOGE("uvc_tcp", "Cannot allocate two 1-bit frames");
      mark_failed();
    }
  }
  bool connected() const { return connected_.load(); }
  void submit(const uint8_t *data) {
    if (!connected()) return;
    // Never replace the tail of a partially transmitted frame.
    if (sending_) {
      if (pending_) ++replaced_;
      memcpy(frames_ + FRAME_BYTES * !slot_, data, FRAME_BYTES);
      pending_ = true;
    } else {
      memcpy(frames_ + FRAME_BYTES * slot_, data, FRAME_BYTES);
      begin_frame_();
    }
  }
  void reset_client() {
    connected_ = false;
    sending_ = pending_ = false;
    sent_ = 0;
    if (client_ >= 0) lwip_close(client_);
    client_ = -1;
  }
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void loop() override {
    if (!network::is_connected()) {
      if (client_ >= 0) reset_client();
      return;
    }
    if (listener_ < 0 && !open_listener_()) return;
    if (client_ < 0) {
      client_ = lwip_accept(listener_, nullptr, nullptr);
      if (client_ < 0) return;
      if (lwip_fcntl(client_, F_SETFL, O_NONBLOCK) < 0) return reset_client();
      int one = 1;
      if (lwip_setsockopt(client_, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one)) != 0)
        ESP_LOGW("uvc_tcp", "TCP_NODELAY failed: %d", errno);
      connected_ = true;
      stats_since_ = millis();
      completed_ = replaced_ = send_us_ = wait_us_ = 0;
    }
    const uint32_t now = millis();
    if (now - stats_since_ >= 5000) {
      const float ms = completed_ ? 0.001f / completed_ : 0;
      ESP_LOGI("uvc_tcp", "frames=%u replaced=%u avg ms send=%.1f wait=%.1f",
               (unsigned) completed_, (unsigned) replaced_, send_us_ * ms, wait_us_ * ms);
      stats_since_ = now;
      completed_ = replaced_ = send_us_ = wait_us_ = 0;
    }
    if (!sending_) {
      char byte;
      int n = lwip_recv(client_, &byte, 1, MSG_DONTWAIT);
      if (n >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) reset_client();
      return;
    }
    for (int i = 0; i < 8 && sending_; ++i) {
      const uint32_t start = micros();
      int n = lwip_send(client_, frames_ + slot_ * FRAME_BYTES + sent_, FRAME_BYTES - sent_, MSG_DONTWAIT);
      const int error = errno;
      call_us_ += micros() - start;
      if (n <= 0) {
        if (!n || (error != EAGAIN && error != EWOULDBLOCK) || millis() - last_progress_ > 1500)
          reset_client();
        break;
      }
      last_progress_ = millis();
      sent_ += n;
      if (sent_ != FRAME_BYTES) continue;
      ++sent_frames_;
      ++completed_;
      send_us_ += call_us_;
      wait_us_ += micros() - started_us_ - call_us_;
      sending_ = false;
      if (pending_) {
        slot_ = !slot_;
        pending_ = false;
        begin_frame_();
      }
    }
  }
 protected:
  void begin_frame_() {
    sending_ = true;
    sent_ = call_us_ = 0;
    last_progress_ = millis();
    started_us_ = micros();
  }
  bool open_listener_() {
    const uint32_t now = millis();
    if (retried_ && now - last_attempt_ < 3000) return false;
    retried_ = true;
    last_attempt_ = now;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port_);
    listener_ = lwip_socket(AF_INET, SOCK_STREAM, 0);
    if (listener_ < 0 || lwip_fcntl(listener_, F_SETFL, O_NONBLOCK) < 0 ||
        lwip_bind(listener_, (sockaddr *)&addr, sizeof(addr)) || lwip_listen(listener_, 1)) {
      if (listener_ >= 0) lwip_close(listener_);
      listener_ = -1;
      status_set_warning();
      return false;
    }
    status_clear_warning();
    return true;
  }

  bool retried_{false};
  uint32_t last_attempt_{0};
  uint16_t port_{8082};
  int listener_{-1}, client_{-1};
  std::atomic<bool> connected_{false};
  bool slot_{false}, sending_{false}, pending_{false};
  uint32_t started_us_{0}, call_us_{0}, stats_since_{0};
  uint32_t completed_{0}, replaced_{0}, send_us_{0}, wait_us_{0};
  uint32_t last_progress_{0};
  uint32_t sent_frames_{0};
  size_t sent_{0};
  static constexpr size_t FRAME_BYTES = 15000;
  uint8_t *frames_{};
};
}
