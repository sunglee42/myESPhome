#pragma once

#include "esphome/core/defines.h"
#ifdef USE_TGLASS_PAD
#include "esphome/core/component.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "driver/touch_sens.h"

namespace esphome::tglass_v2 {

class SidePad : public binary_sensor::BinarySensor, public PollingComponent {
 public:
  void set_sensitivity(float value) { sensitivity_ = value; }
  void setup() override;
  void update() override;

 protected:
  touch_sensor_handle_t controller_{};
  touch_channel_handle_t pad_{};
  float sensitivity_{};
  float baseline_{};
  uint32_t minimum_{UINT32_MAX}, maximum_{}, last_log_{};
  uint8_t warmup_{};
  bool pressed_{};
};

}  // namespace esphome::tglass_v2
#endif
