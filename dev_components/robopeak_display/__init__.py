"""Stream a sequence of immutable ESPHome images to a RoboPeak USB display."""
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import image
from esphome.const import CONF_ID
from esphome.components.esp32 import only_on_variant, VARIANT_ESP32S3

DEPENDENCIES = ["esp32", "image"]
AUTO_LOAD = ["display"]
MULTI_CONF = False
Display = cg.esphome_ns.namespace("robopeak_display").class_("RoboPeakDisplay", cg.Component)
CONFIG_SCHEMA = cv.All(
    cv.Schema({
        cv.GenerateID(): cv.declare_id(Display),
        cv.Optional("touch_preview", default=False): cv.boolean,
        cv.Optional("touch_photos"): cv.All(cv.ensure_list(cv.use_id(image.Image_)), cv.Length(min=4, max=4)),
        cv.Required("frames"): cv.All(cv.ensure_list(cv.use_id(image.Image_)), cv.Length(min=1)),
        cv.Optional("frame_interval", default="1s"): cv.positive_time_period_milliseconds,
    }).extend(cv.COMPONENT_SCHEMA),
    only_on_variant(supported=[VARIANT_ESP32S3]),
)

async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    for frame in config["frames"]:
        cg.add(var.add_frame(await cg.get_variable(frame)))
    cg.add(var.set_interval_ms(config["frame_interval"].total_milliseconds))
    cg.add(var.set_touch_preview(config["touch_preview"] or "touch_photos" in config))
    for photo in config.get("touch_photos", []):
        cg.add(var.add_photo(await cg.get_variable(photo)))
