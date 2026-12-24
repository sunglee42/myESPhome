import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import switch
from .. import Source, UsbUvcCamera

DEPENDENCIES = ["usbuvc_custom"]
CONFIG_SCHEMA = switch.switch_schema(Source).extend({
    cv.GenerateID("usbuvc_custom_id"): cv.use_id(UsbUvcCamera),
})


async def to_code(config):
    camera = await cg.get_variable(config["usbuvc_custom_id"])
    source = await switch.new_switch(config)
    cg.add(source.set_camera(camera))
