#pragma once
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/components/network/util.h"
#include <lwip/sockets.h>
#include <atomic>
#include <cstring>

namespace esphome::binary_image_server {
// One persistent TCP stream. Each frame is exactly 300 rows of 50 bytes.
class Server : public Component {
 public:
  void set_port(uint16_t port) { port_ = port; }
  uint32_t sent_frames() const { return sent_frames_; }
  bool connected() const { return client_ >= 0; }  // Main loop only, including partial sends.
  bool ready() const { return ready_.load(); }
  void submit(const uint8_t *data) {
    if (!ready()) return;
    memcpy(frame_, data, sizeof(frame_));
    sent_ = 0;
    last_progress_ = millis();
    ready_ = false;
  }
  void reset_client() {
    ready_ = false;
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
      ready_ = true;
    }
    if (ready()) {
      char byte;
      int n = lwip_recv(client_, &byte, 1, MSG_DONTWAIT);
      if (n >= 0 || errno != EAGAIN) reset_client();
      return;
    }
    int n = lwip_send(client_, frame_ + sent_, sizeof(frame_) - sent_, MSG_DONTWAIT);
    if (n > 0) {
      last_progress_ = millis();
      sent_ += n;
      ready_ = sent_ == sizeof(frame_);
      if (ready_) ++sent_frames_;
    } else if (n == 0 || errno != EAGAIN || millis() - last_progress_ > 1500) {
      reset_client();
    }
  }
 protected:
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
  std::atomic<bool> ready_{false};
  uint32_t last_progress_{0};
  uint32_t sent_frames_{0};
  size_t sent_{0};
  uint8_t frame_[15000];
};
}
