import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import select
from .. import MODES, OutputMode, UsbUvcCamera, register_output_mode

DEPENDENCIES = ["usbuvc_custom"]
CONFIG_SCHEMA = select.select_schema(OutputMode).extend({
    cv.GenerateID("usbuvc_custom_id"): cv.use_id(UsbUvcCamera),
    cv.Optional("initial_option", default=MODES[0]): cv.one_of(*MODES),
})


async def to_code(config):
    camera = await cg.get_variable(config["usbuvc_custom_id"])
    await register_output_mode(camera, config)
