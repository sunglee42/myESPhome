#include "motion.h"
#ifdef USE_TGLASS_MOTION
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "tglass_bosch/BHI260AP.fw.h"
#include <algorithm>
#include <cmath>

namespace esphome::tglass_v2 {
static const char *const TAG = "tglass.imu";

int8_t Motion::read_reg_(uint8_t reg, uint8_t *data, uint32_t len, void *ctx) {
  auto *self = static_cast<Motion *>(ctx);
  self->enable();
  self->write_byte(reg);
  self->read_array(data, len);
  self->disable();
  return BHY2_OK;
}

int8_t Motion::write_reg_(uint8_t reg, const uint8_t *data, uint32_t len, void *ctx) {
  auto *self = static_cast<Motion *>(ctx);
  self->enable();
  self->write_byte(reg);
  self->write_array(data, len);
  self->disable();
  return BHY2_OK;
}

bool Motion::check_(int8_t result, const char *step) {
  if (result == BHY2_OK)
    return true;
  ESP_LOGE(TAG, "BHI260AP %s failed (%d)", step, int(result));
  mark_failed();
  return false;
}

void Motion::setup() {
  spi_setup();
  power_->setup();
  power_->digital_write(true);
  reset_->setup();
  reset_->digital_write(false);
  delay(10);
  reset_->digital_write(true);
  delay(20);

  auto wait = [](uint32_t us, void *) { delayMicroseconds(us); };
  uint8_t product = 0;
  if (!check_(bhy2_init(BHY2_SPI_INTERFACE, read_reg_, write_reg_, wait, 256, this, &dev_), "SPI") ||
      !check_(bhy2_soft_reset(&dev_), "reset") ||
      !check_(bhy2_get_product_id(&product, &dev_), "product ID"))
    return;
  if (product != BHY2_PRODUCT_ID) {
    ESP_LOGE(TAG, "Unexpected BHI260AP product ID 0x%02X", product);
    mark_failed();
    return;
  }
  if (!check_(bhy2_upload_firmware_to_ram(bhy2_firmware_image, sizeof(bhy2_firmware_image), &dev_), "RAM upload") ||
      !check_(bhy2_boot_from_ram(&dev_), "boot") ||
      !check_(bhy2_get_and_process_fifo(fifo_, sizeof(fifo_), &dev_), "initial FIFO") ||
      !check_(bhy2_update_virtual_sensor_list(&dev_), "sensor list"))
    return;

  // Six-axis fusion needs no magnetometer. Yaw is relative to startup.
  constexpr uint8_t rotation = BHY2_SENSOR_ID_GAMERV;
  if (!bhy2_is_sensor_available(rotation, &dev_)) {
    ESP_LOGE(TAG, "BHI260AP firmware lacks game rotation vector");
    mark_failed();
    return;
  }
  if (!check_(bhy2_register_fifo_parse_callback(rotation, rotation_, this, &dev_), "callback") ||
      !check_(bhy2_set_virt_sensor_cfg(rotation, 25.0f, 0, &dev_), "enable rotation"))
    return;
  ESP_LOGI(TAG, "BHI260AP 0x%02X ready, rotation 25 Hz", product);
  set_interval(100, [this]() {
    const int8_t result = bhy2_get_and_process_fifo(fifo_, sizeof(fifo_), &dev_);
    if (result != BHY2_OK && !status_has_warning()) {
      ESP_LOGW(TAG, "BHI260AP FIFO error %d", int(result));
      status_set_warning();
    }
  });
}

void Motion::rotation_(const bhy2_fifo_parse_data_info *info, void *ctx) {
  if (info->data_size < 8)
    return;
  auto *self = static_cast<Motion *>(ctx);
  const auto *p = info->data_ptr;
  // Bosch transmits a little-endian Q14 quaternion in x, y, z, w order.
  const float x = BHY2_LE2S16(p) / 16384.0f;
  const float y = BHY2_LE2S16(p + 2) / 16384.0f;
  const float z = BHY2_LE2S16(p + 4) / 16384.0f;
  const float w = BHY2_LE2S16(p + 6) / 16384.0f;
  const float norm = sqrtf(x * x + y * y + z * z + w * w);
  if (norm < 0.5f)
    return;
  const uint32_t now = millis();
  const float unit[4]{x / norm, y / norm, z / norm, w / norm};
  float dot = 0.0f;
  for (unsigned i = 0; i < 4; ++i)
    dot += unit[i] * self->reference_[i];
  // Compare against a fixed reference so gradual changes also reset the timer.
  constexpr float COS_HALF_3_DEGREES = 0.9996573f;
  if (!self->have_reference_ || now - self->last_sample_ms_ > 500U || fabsf(dot) < COS_HALF_3_DEGREES) {
    std::copy_n(unit, 4, self->reference_);
    self->have_reference_ = true;
    self->reference_ms_ = now;
  }
  self->last_sample_ms_ = now;

  constexpr float DEG = 57.2957795f;
  self->angles_[0] = atan2f(2 * (w * x + y * z), 1 - 2 * (x * x + y * y)) * DEG;
  self->angles_[1] = asinf(std::clamp(2 * (w * y - z * x), -1.0f, 1.0f)) * DEG;
  self->angles_[2] = atan2f(2 * (w * z + x * y), 1 - 2 * (y * y + z * z)) * DEG;
  self->fresh_ = true;
}

bool Motion::is_still_for(uint32_t duration_ms) const {
  const uint32_t now = millis();
  return !is_failed() && have_reference_ && now - last_sample_ms_ <= 500U && now - reference_ms_ >= duration_ms;
}

void Motion::update() {
  if (!fresh_) {
    if (!status_has_warning())
      ESP_LOGW(TAG, "No BHI260AP rotation sample this interval");
    status_set_warning();
    return;
  }
  fresh_ = false;
  status_clear_warning();
  for (unsigned i = 0; i < 3; ++i)
    axes_[i]->publish_state(angles_[i]);
}

}  // namespace esphome::tglass_v2
#endif
