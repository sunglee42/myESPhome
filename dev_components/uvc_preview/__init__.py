import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components.esp32 import add_idf_component
from esphome.const import CONF_ID

DEPENDENCIES = ["esp32", "display", "psram"]
Preview = cg.esphome_ns.namespace("uvc_preview").class_("Preview")
CONFIG_SCHEMA = cv.Schema({cv.GenerateID(): cv.declare_id(Preview)})


async def to_code(config):
    cg.new_Pvariable(config[CONF_ID])
    cg.add_library("JPEGDEC", "1.8.4", "https://github.com/esphome-libs/JPEGDEC#1.8.4-esphome.4")
    add_idf_component(name="espressif/esp-dsp", ref="1.8.2")
