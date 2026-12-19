from pathlib import Path

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import git, pins
from esphome.components import sensor, spi
from esphome.components.esp32 import add_extra_build_file, only_on_variant
from esphome.const import CONF_ID

from . import tglass_ns

DEPENDENCIES = ["spi"]
Motion = tglass_ns.class_("Motion", cg.PollingComponent, spi.SPIDevice)
AXES = ("roll", "pitch", "yaw")
CONFIG_SCHEMA = cv.All(
    cv.Schema({
        cv.GenerateID(): cv.declare_id(Motion),
        cv.Required("power_pin"): pins.gpio_output_pin_schema,
        cv.Required("reset_pin"): pins.gpio_output_pin_schema,
        **{cv.Required(axis): sensor.sensor_schema(unit_of_measurement="°", accuracy_decimals=1)
           for axis in AXES},
    }).extend(cv.polling_component_schema("1s")).extend(spi.spi_device_schema()),
    only_on_variant(supported=["ESP32S3"]),
)


async def to_code(config):
    # Use the same Bosch C API and RAM image as the V2 factory example.
    source = Path("libdeps/SensorLib/src/bosch")
    repo, _ = git.clone_or_update(
        url="https://github.com/Xinyuan-LilyGO/T-GlassV2.git",
        ref="35a3dca16b0908a7ae91c9ceaedc9a0200feea63",
        domain="tglass_v2", refresh=None, subpath=source,
    )
    for file in ("bhy2.h", "bhy2.c", "bhy2_defs.h", "bhy2_hif.h", "bhy2_hif.c", "firmware/BHI260AP.fw.h"):
        add_extra_build_file("src/tglass_bosch/" + Path(file).name, repo / source / file)
    cg.add_define("USE_TGLASS_MOTION")
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await spi.register_spi_device(var, config)
    cg.add(var.set_power_pin(await cg.gpio_pin_expression(config["power_pin"])))
    cg.add(var.set_reset_pin(await cg.gpio_pin_expression(config["reset_pin"])))
    for index, axis in enumerate(AXES):
        cg.add(var.set_axis(index, await sensor.new_sensor(config[axis])))
