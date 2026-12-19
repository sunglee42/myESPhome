#pragma once
#include "esphome/core/defines.h"
#ifdef USE_TGLASS_MOTION
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/spi/spi.h"
#include "tglass_bosch/bhy2.h"

namespace esphome::tglass_v2 {

class Motion : public PollingComponent,
               public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_LOW,
                                     spi::CLOCK_PHASE_LEADING, spi::DATA_RATE_4MHZ> {
 public:
  void set_power_pin(GPIOPin *pin) { power_ = pin; }
  void set_reset_pin(GPIOPin *pin) { reset_ = pin; }
  void set_axis(unsigned i, sensor::Sensor *axis) { axes_[i] = axis; }
  void setup() override;
  void update() override;

 protected:
  static int8_t read_reg_(uint8_t reg, uint8_t *data, uint32_t len, void *ctx);
  static int8_t write_reg_(uint8_t reg, const uint8_t *data, uint32_t len, void *ctx);
  static void rotation_(const bhy2_fifo_parse_data_info *info, void *ctx);
  bool check_(int8_t result, const char *step);
  GPIOPin *power_{}, *reset_{};
  sensor::Sensor *axes_[3]{};
  bhy2_dev dev_{};
  uint8_t fifo_[1024]{};
  float angles_[3]{};
  bool fresh_{false};
};

}  // namespace esphome::tglass_v2
#endif
