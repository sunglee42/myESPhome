import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import robopeak_display
from esphome.const import CONF_ID

DEPENDENCIES = ["wifi", "psram", "robopeak_display"]
Player = cg.esphome_ns.namespace("robopeak_mjpeg").class_("Player", cg.Component)
CONFIG_SCHEMA = cv.Schema({
    cv.GenerateID(): cv.declare_id(Player),
    cv.Required("display_id"): cv.use_id(robopeak_display.Display),
}).extend(cv.COMPONENT_SCHEMA)

async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.attach(await cg.get_variable(config["display_id"])))
