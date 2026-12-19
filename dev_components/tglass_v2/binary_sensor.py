import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor
from esphome.components.esp32 import include_builtin_idf_component, only_on_variant

from . import tglass_ns

CONFLICTS_WITH = ["esp32_touch"]
SidePad = tglass_ns.class_("SidePad", binary_sensor.BinarySensor, cg.PollingComponent)
CONFIG_SCHEMA = cv.All(
    binary_sensor.binary_sensor_schema(SidePad)
    .extend({cv.Optional("sensitivity", default="2%"): cv.All(cv.percentage, cv.Range(min=0.001))})
    .extend(cv.polling_component_schema("20ms")),
    only_on_variant(supported=["ESP32S3"]),
)


async def to_code(config):
    include_builtin_idf_component("esp_driver_touch_sens")
    cg.add_define("USE_TGLASS_PAD")
    pad = await binary_sensor.new_binary_sensor(config)
    await cg.register_component(pad, config)
    cg.add(pad.set_sensitivity(config["sensitivity"]))
