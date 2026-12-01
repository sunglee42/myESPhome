#include "robopeak_display.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esp_intr_alloc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>

namespace esphome::robopeak_display {
static constexpr char TAG[] = "robopeak";
static constexpr unsigned WIDTH = 320, HEIGHT = 240;
static constexpr size_t FRAME_BYTES = WIDTH * HEIGHT * 2;
static constexpr size_t CHUNK = 4096;  // Multiple of all full-speed bulk packet sizes.

void RoboPeakDisplay::library_task_(void *) {
  for (;;) {
    uint32_t flags = 0;
    usb_host_lib_handle_events(portMAX_DELAY, &flags);
    if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS)
      usb_host_device_free_all();
  }
}

void RoboPeakDisplay::setup() {
  usb_host_config_t host{};
  host.intr_flags = ESP_INTR_FLAG_LOWMED;
  esp_err_t err = usb_host_install(&host);
  if (err == ESP_OK) {
    usb_host_client_config_t config{};
    config.max_num_event_msg = 8;
    config.async.client_event_callback = client_event_;
    config.async.callback_arg = this;
    err = usb_host_client_register(&config, &client_);
    if (err == ESP_OK)
      err = usb_host_transfer_alloc(CHUNK, 0, &transfer_);
    if (err == ESP_OK && xTaskCreate(library_task_, "robopeak_usb", 4096, nullptr, 5, nullptr) != pdPASS)
      err = ESP_ERR_NO_MEM;
    if (err != ESP_OK) {
      if (transfer_) usb_host_transfer_free(transfer_);
      if (client_) usb_host_client_deregister(client_);
      usb_host_uninstall();
    }
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "USB Host setup: %s", esp_err_to_name(err));
    mark_failed();
    return;
  }
  ESP_LOGI(TAG, "Waiting for RoboPeak FCCF:A001");
}

void RoboPeakDisplay::client_event_(const usb_host_client_event_msg_t *event, void *arg) {
  auto *self = static_cast<RoboPeakDisplay *>(arg);
  if (event->event == USB_HOST_CLIENT_EVENT_NEW_DEV)
    self->pending_address_ = event->new_dev.address;
  else if (event->event == USB_HOST_CLIENT_EVENT_DEV_GONE && event->dev_gone.dev_hdl == self->device_)
    self->disconnected_ = true;
}

void RoboPeakDisplay::open_(uint8_t address) {
  usb_device_handle_t dev{};
  if (usb_host_device_open(client_, address, &dev) != ESP_OK) return;
  const usb_device_desc_t *desc{};
  const usb_config_desc_t *config{};
  if (usb_host_get_device_descriptor(dev, &desc) == ESP_OK) {
    ESP_LOGI(TAG, "USB %04X:%04X", desc->idVendor, desc->idProduct);
    if (desc->idVendor == 0xfccf && desc->idProduct == 0xa001 &&
        usb_host_get_active_config_descriptor(dev, &config) == ESP_OK) {
      int iface = -1;
      const auto *p = reinterpret_cast<const uint8_t *>(config);
      size_t remaining = config->wTotalLength;
      while (remaining >= 2 && p[0] >= 2 && p[0] <= remaining) {
        if (p[1] == USB_B_DESCRIPTOR_TYPE_INTERFACE)
          iface = p[0] >= 9 && p[3] == 0 ? p[2] : -1;
        if (iface >= 0 && p[1] == USB_B_DESCRIPTOR_TYPE_ENDPOINT && p[0] >= 7 &&
            !(p[2] & 0x80) && (p[3] & 3) == 2 && p[5] == 0 &&
            (p[4] == 16 || p[4] == 32 || p[4] == 64) &&
            usb_host_interface_claim(client_, dev, iface, 0) == ESP_OK) {
          device_ = dev;
          interface_ = iface;
          endpoint_ = p[2];
          packet_size_ = p[4];
          frame_ = byte_offset_ = 0;
          next_frame_ = millis();
          ESP_LOGI(TAG, "Display ready, OUT 0x%02X, packet %u bytes", endpoint_, packet_size_);
          return;
        }
        remaining -= p[0];
        p += p[0];
      }
      ESP_LOGE(TAG, "No usable display bulk OUT endpoint");
    }
  }
  usb_host_device_close(client_, dev);
}

void RoboPeakDisplay::loop() {
  usb_host_client_handle_events(client_, 0);
  if (disconnected_) {
    if (in_flight_) return;
    usb_host_interface_release(client_, device_, interface_);
    usb_host_device_close(client_, device_);
    device_ = nullptr;
    disconnected_ = false;
    ESP_LOGI(TAG, "Display unplugged");
  }
  if (pending_address_) {
    const uint8_t address = pending_address_;
    pending_address_ = 0;
    if (!device_) open_(address);
  }
  if (device_ && !in_flight_ && int32_t(millis() - next_frame_) >= 0)
    send_chunk_();
}

void RoboPeakDisplay::retry_frame_() {
  byte_offset_ = 0;
  next_frame_ = millis() + 500;
}

void RoboPeakDisplay::transfer_done_(usb_transfer_t *t) {
  auto *self = static_cast<RoboPeakDisplay *>(t->context);
  self->in_flight_ = false;
  if (t->status != USB_TRANSFER_STATUS_COMPLETED || t->actual_num_bytes != t->num_bytes) {
    ESP_LOGW(TAG, "Bulk OUT status %d, sent %d/%d", int(t->status), t->actual_num_bytes, t->num_bytes);
    if (t->status == USB_TRANSFER_STATUS_STALL) {
      usb_host_endpoint_halt(self->device_, self->endpoint_);
      usb_host_endpoint_flush(self->device_, self->endpoint_);
      usb_host_endpoint_clear(self->device_, self->endpoint_);
    }
    self->retry_frame_();
  } else if (self->byte_offset_ == FRAME_BYTES) {
    ESP_LOGD(TAG, "Frame %u sent", unsigned(self->frame_));
    self->frame_ = (self->frame_ + 1) % self->frames_.size();
    self->byte_offset_ = 0;
    self->next_frame_ = millis() + self->interval_;
  }
}

void RoboPeakDisplay::send_chunk_() {
  const auto *image = frames_[frame_];
  auto *dst = transfer_->data_buffer;
  size_t used = 0;
  while (used < CHUNK && byte_offset_ < FRAME_BYTES) {
    const size_t start = used;
    if (byte_offset_ == 0) {
      // Start + clear dirty + raw BITBLT; x, y, width, height (LE16), COPY.
      const uint8_t header[] = {0xc2, 0, 0, 0, 0, 0x40, 0x01, 0xf0, 0, 0};
      memcpy(dst + used, header, sizeof(header));
      used += sizeof(header);
    } else {
      dst[used++] = 0x02;
    }
    while (used - start < packet_size_ && byte_offset_ < FRAME_BYTES) {
      const unsigned pixel = byte_offset_ / 2;
      const int x = pixel % WIDTH, y = pixel / WIDTH;
      Color c = Color::BLACK;
      if (x < image->get_width() && y < image->get_height()) c = image->get_pixel(x, y);
      // Linux fb_var_screeninfo specifies red at bit 0 and blue at bit 11.
      uint16_t bgr = ((c.b & 0xf8) << 8) | ((c.g & 0xfc) << 3) | (c.r >> 3);
      dst[used++] = byte_offset_ & 1 ? bgr >> 8 : bgr & 0xff;
      ++byte_offset_;
    }
  }
  transfer_->device_handle = device_;
  transfer_->bEndpointAddress = endpoint_;
  transfer_->num_bytes = used;
  transfer_->callback = transfer_done_;
  transfer_->context = this;
  const esp_err_t err = usb_host_transfer_submit(transfer_);
  if (err == ESP_OK) in_flight_ = true;
  else {
    ESP_LOGW(TAG, "Bulk OUT submit: %s", esp_err_to_name(err));
    retry_frame_();
  }
}
}  // namespace esphome::robopeak_display
