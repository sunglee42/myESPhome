#pragma once
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include <lwip/sockets.h>

namespace esphome::binary_image_receiver {
class Receiver : public Component {
 public:
  void set_port(uint16_t port) { address_.sin_port = htons(port); }
  void set_host(const char *ip) {
    address_.sin_family = AF_INET;
    address_.sin_addr.s_addr = inet_addr(ip);
  }
  bool pixel(int x, int y) const {
    if (!valid_ || x < 0 || x >= 400 || y < 0 || y >= 300) return false;
    return frames_[!writing_][50 * y + x / 8] & (128 >> (x % 8));
  }
  void loop() override {
    const auto now = millis();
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
    int n = lwip_recv(fd_, frames_[writing_] + used_, 15000 - used_, MSG_DONTWAIT);
    if (n > 0) {
      progress_ = now;
      used_ += n;
      if (used_ == 15000) {
        writing_ = !writing_;
        valid_ = true;
        used_ = 0;
      }
    } else if (n == 0 || errno != EAGAIN) {
      disconnect_();
    }
  }
 protected:
  void disconnect_() {
    lwip_close(fd_);
    fd_ = -1;
    used_ = 0;
    valid_ = false;
    progress_ = millis();
  }
  sockaddr_in address_{};
  int fd_{-1};
  bool writing_{false}, valid_{false}, connecting_{false};
  size_t used_{0};
  uint32_t progress_{0};
  uint8_t frames_[2][15000];
};
}
