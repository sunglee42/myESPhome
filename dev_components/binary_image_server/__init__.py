import esphome.codegen as cg
import esphome.config_validation as cv

from esphome.components import socket

DEPENDENCIES = ['esp32', 'network']
Server = cg.esphome_ns.namespace("binary_image_server").class_("Server", cg.Component)
CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(Server),
        cv.Optional("port", default=8082): cv.port,
    }
).extend(cv.COMPONENT_SCHEMA)


CONFIG_SCHEMA = cv.All(
    CONFIG_SCHEMA,
    socket.consume_sockets(1, "binary_image_server"),
    socket.consume_sockets(1, "binary_image_server", socket.SocketType.TCP_LISTEN),
)


async def to_code(config):
    var = cg.new_Pvariable(config["id"])
    await cg.register_component(var, config)
    cg.add(var.set_port(config["port"]))
