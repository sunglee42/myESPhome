import esphome.codegen as cg
import esphome.config_validation as cv

DEPENDENCIES = []
Dither = cg.esphome_ns.namespace("image_dither").class_("Dither", cg.Component)
CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(Dither),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config["id"])
    await cg.register_component(var, config)
