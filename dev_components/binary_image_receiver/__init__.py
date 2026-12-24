import esphome.codegen as cg
import esphome.config_validation as cv

from esphome.components import socket

DEPENDENCIES = ['esp32', 'network']
Receiver = cg.esphome_ns.namespace("binary_image_receiver").class_("Receiver", cg.Component)
CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(Receiver),
        cv.Optional("port", default=8082): cv.port,
        cv.Required("host"): cv.ipv4address,
    }
).extend(cv.COMPONENT_SCHEMA)


CONFIG_SCHEMA = cv.All(
    CONFIG_SCHEMA,
    socket.consume_sockets(1, "binary_image_receiver"),
)


async def to_code(config):
    var = cg.new_Pvariable(config["id"])
    await cg.register_component(var, config)
    cg.add(var.set_port(config["port"]))
    cg.add(var.set_host(str(config["host"])))
