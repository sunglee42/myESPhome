#include "side_pad.h"
#ifdef USE_TGLASS_PAD
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include <algorithm>

namespace esphome::tglass_v2 {
static const char *const TAG = "tglass.pad";

void SidePad::setup() {
  // GPIO14 is a normal ESP32-S3 touch channel when waterproof shielding is disabled.
  touch_sensor_sample_config_t sample = TOUCH_SENSOR_V2_DEFAULT_SAMPLE_CONFIG(
      500, TOUCH_VOLT_LIM_L_0V5, TOUCH_VOLT_LIM_H_2V7);
  touch_sensor_config_t config = TOUCH_SENSOR_DEFAULT_BASIC_CONFIG(1, &sample);
  config.meas_interval_us = 10000;
  touch_channel_config_t channel{};
  channel.charge_speed = TOUCH_CHARGE_SPEED_7;
  channel.init_charge_volt = TOUCH_INIT_CHARGE_VOLT_DEFAULT;
  channel.active_thresh[0] = 200;  // Only software below decides when to publish.
  esp_err_t err = touch_sensor_new_controller(&config, &controller_);
  if (err == ESP_OK)
    err = touch_sensor_new_channel(controller_, 14, &channel, &pad_);
  if (err == ESP_OK)
    err = touch_sensor_enable(controller_);
  if (err == ESP_OK)
    err = touch_sensor_start_continuous_scanning(controller_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "GPIO14 setup failed: %s", esp_err_to_name(err));
    mark_failed();
    return;
  }
  publish_state(false);
}

void SidePad::update() {
  uint32_t raw = 0;
  const auto err = touch_channel_read_data(pad_, TOUCH_CHAN_DATA_TYPE_RAW, &raw);
  const uint32_t now = millis();
  if (err != ESP_OK || raw == 0) {
    if (now - last_log_ >= 1000) {
      ESP_LOGW(TAG, "GPIO14 invalid sample: %s, raw=%u", esp_err_to_name(err), unsigned(raw));
      last_log_ = now;
    }
    return;
  }

  minimum_ = std::min(minimum_, raw);
  maximum_ = std::max(maximum_, raw);
  // Average one second of untouched readings, then follow slow drift only while released.
  if (warmup_ < 50) {
    baseline_ += (float(raw) - baseline_) / ++warmup_;
  } else {
    const float delta = float(raw) - baseline_;
    const float threshold = baseline_ * sensitivity_;
    const bool down = delta > threshold * (pressed_ ? 0.5f : 1.0f);
    if (down != pressed_) {
      pressed_ = down;
      publish_state(down);
    }
    if (!down)
      baseline_ += delta / 64.0f;
  }
  if (now - last_log_ >= 1000) {
    ESP_LOGD(TAG, "GPIO14 raw=%u min=%u max=%u baseline=%.1f trigger=%.1f", unsigned(raw),
             unsigned(minimum_), unsigned(maximum_), baseline_, baseline_ * (1.0f + sensitivity_));
    minimum_ = UINT32_MAX;
    maximum_ = 0;
    last_log_ = now;
  }
}

}  // namespace esphome::tglass_v2
#endif
