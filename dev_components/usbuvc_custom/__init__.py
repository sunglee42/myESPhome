"""ESPHome native component for USB UVC cameras (ESP32-S3/P4).

Streams MJPEG video to Home Assistant via the native camera API,
mirroring the behaviour of esp32_camera but sourcing frames from
a USB Video Class device instead of a parallel-bus sensor.
"""

# Derived from usbuvc_trial by @SeByDocKy.

import math
from esphome.core import CORE
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation, final_validate as fv
from esphome.components import select as select_core, switch as switch_core
from esphome.components.esp32 import add_idf_component, add_idf_sdkconfig_option
from esphome.const import (
    CONF_ID,
    CONF_TRIGGER_ID,
)
from esphome.core.entity_helpers import setup_entity

# Declare types without importing optional external components in local builds.
Server = cg.esphome_ns.namespace("binary_image_server").class_("Server", cg.Component)
Dither = cg.esphome_ns.namespace("image_dither").class_("Dither", cg.Component)

DEPENDENCIES = ["esp32", "psram"]
AUTO_LOAD = ["camera", "select", "switch"]

# ------------------------------------------------------------------ namespace
usbuvc_custom_ns = cg.esphome_ns.namespace("usbuvc_custom")

camera_ns = cg.esphome_ns.namespace("camera")
CameraBase = camera_ns.class_("Camera", cg.EntityBase, cg.Component)

UsbUvcCamera = usbuvc_custom_ns.class_("UsbUvcCamera", CameraBase)

# Trigger types
UsbUvcStreamStartTrigger = usbuvc_custom_ns.class_(
    "UsbUvcStreamStartTrigger", automation.Trigger.template()
)
UsbUvcStreamStopTrigger = usbuvc_custom_ns.class_(
    "UsbUvcStreamStopTrigger", automation.Trigger.template()
)
UsbUvcCameraImageData = usbuvc_custom_ns.struct("UsbUvcCameraImageData")
UsbUvcImageTrigger = usbuvc_custom_ns.class_(
    "UsbUvcImageTrigger", automation.Trigger.template(UsbUvcCameraImageData)
)

# Action types
UsbUvcStartStreamAction = usbuvc_custom_ns.class_(
    "UsbUvcStartStreamAction", automation.Action
)
UsbUvcStopStreamAction = usbuvc_custom_ns.class_(
    "UsbUvcStopStreamAction", automation.Action
)


# ---------------------------------------------------------------- config keys
CONF_FPS                    = "fps"
CONF_MAX_FRAMERATE          = "max_framerate"
CONF_IDLE_FRAMERATE         = "idle_framerate"
CONF_FRAME_BUFFER_COUNT     = "frame_buffer_count"
CONF_URB_COUNT              = "urb_count"
CONF_URB_SIZE               = "urb_size"
CONF_FRAME_SIZE_MAX         = "frame_size_max"
CONF_TRANSFER_MAX_SIZE      = "transfer_max_size"
CONF_START_STREAMING        = "start_streaming_at_init"
CONF_DOWNSAMPLING_FACTOR    = "downsampling_factor"
CONF_CONNECT_TIMEOUT        = "connect_timeout"
CONF_ON_STREAM_START        = "on_stream_start"
CONF_ON_STREAM_STOP         = "on_stream_stop"
CONF_ON_IMAGE               = "on_image"

OutputMode = usbuvc_custom_ns.class_("OutputMode", select_core.Select)
Source = usbuvc_custom_ns.class_("Source", switch_core.Switch)
MODES = ["480x320 Color", "126x126 Color", "400x300 B&W Dither"]
CAMERA = cv.Schema({
    cv.Required("vid"): cv.hex_uint16_t,
    cv.Required("pid"): cv.hex_uint16_t,
    cv.Optional("uvc_stream_index", default=0): cv.int_range(min=0, max=7),
    cv.Optional("address", default=0): cv.int_range(min=0, max=127),
})


def validate_sources(config):
    if config["local_preview"]:
        if not config.get("internal") or "on_image" in config:
            raise cv.Invalid("local_preview requires internal: true and no JPEG on_image")
        if "server_id" in config or "dither_id" in config:
            raise cv.Invalid("local_preview does not use a server or dither")
    else:
        config = cv.Schema({
            cv.GenerateID("dither_id"): cv.use_id(Dither),
            cv.GenerateID("server_id"): cv.use_id(Server),
        }, extra=cv.ALLOW_EXTRA)(config)
    sources = config["cameras"]
    if len(sources) == 2:
        a, b = sources
        if (a["vid"], a["pid"]) == (b["vid"], b["pid"]):
            if (a["address"] or b["address"]) and (not a["address"] or not b["address"] or a["address"] == b["address"]):
                raise cv.Invalid("Omit both addresses for auto-detection or provide two distinct USB addresses")
    return config


def validate_controls(config):
    full = fv.full_config.get()
    for platform, key, required in (
        ("switch", "camera_switch", len(config["cameras"]) == 2),
        ("select", "output_mode", not config["local_preview"]),
    ):
        count = int(key in config) + sum(
            item.get("platform") == "usbuvc_custom"
            for item in full.get(platform, [])
        )
        if count != int(required):
            raise cv.Invalid(
                f"Expected {int(required)} usbuvc_custom {platform} for this camera configuration. "
                f"Use the top-level platform or the inline {key} setting only once."
            )
    return config


FINAL_VALIDATE_SCHEMA = validate_controls

CONFIG_SCHEMA = cv.All(
    cv.ENTITY_BASE_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(UsbUvcCamera),
            cv.Required("cameras"): cv.All(cv.ensure_list(CAMERA), cv.Length(min=1, max=2)),
            cv.Optional("output_mode"): select_core.select_schema(OutputMode).extend({
                cv.Optional("initial_option", default=MODES[0]): cv.one_of(*MODES),
            }),
            cv.Optional("camera_switch"): switch_core.switch_schema(Source),
            cv.Optional("local_preview", default=False): cv.boolean,
            cv.Optional("dither_id"): cv.string,
            cv.Optional("server_id"): cv.string,
            cv.Optional("jpeg_quality", default=70): cv.int_range(min=1, max=100),
            cv.Optional("resolution", default="480X320"): cv.one_of("480X320"),
            cv.Optional(CONF_FPS, default=0): cv.int_range(min=0, max=60),
            cv.Optional(CONF_MAX_FRAMERATE, default="10 fps"): cv.All(
                cv.framerate, cv.Range(min=0, min_included=False, max=15)
            ),
            cv.Optional("color_126_framerate"): cv.All(cv.framerate, cv.Range(min=1, max=30)),
            cv.Optional("mono_400_jpeg", default=True): cv.boolean,
            cv.Optional("mono_400_framerate"): cv.All(cv.framerate, cv.Range(min=1, max=30)),
            cv.Optional(CONF_IDLE_FRAMERATE, default="0 fps"): cv.All(
                cv.framerate, cv.Range(min=0, max=1)
            ),
            cv.Optional(CONF_FRAME_BUFFER_COUNT, default=3): cv.int_range(min=1, max=8),
            cv.Optional(CONF_URB_COUNT, default=3): cv.int_range(min=1, max=8),
            cv.Optional(CONF_URB_SIZE, default=10240): cv.int_range(min=512, max=65536),
            cv.Optional(CONF_FRAME_SIZE_MAX, default=0): cv.positive_int,
            cv.Optional("idle_timeout"): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_START_STREAMING, default=True): cv.boolean,
            cv.Optional(CONF_DOWNSAMPLING_FACTOR, default=1): cv.int_range(min=1, max=60),
            cv.Optional(CONF_CONNECT_TIMEOUT, default="5s"): cv.positive_time_period_milliseconds,
            # transfer_max_size : taille max du buffer de control transfer USB.
            # Remplace CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE dans sdkconfig.
            # Valeur recommandée : 2048 pour les caméras avec de gros descripteurs
            # (ex. wTotalLength > 256 bytes).  0 = utiliser la valeur IDF par défaut.
            cv.Optional(CONF_TRANSFER_MAX_SIZE, default=2048): cv.int_range(min=0, max=8192),
            cv.Optional(CONF_ON_STREAM_START): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(UsbUvcStreamStartTrigger)}
            ),
            cv.Optional(CONF_ON_STREAM_STOP): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(UsbUvcStreamStopTrigger)}
            ),
            cv.Optional(CONF_ON_IMAGE): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(UsbUvcImageTrigger)}
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
    validate_sources,
)

# ---------------------------------------------------------------- action schemas
USBUVC_START_STREAM_ACTION_SCHEMA = automation.maybe_simple_id(
    {cv.GenerateID(): cv.use_id(UsbUvcCamera)}
)
USBUVC_STOP_STREAM_ACTION_SCHEMA = automation.maybe_simple_id(
    {cv.GenerateID(): cv.use_id(UsbUvcCamera)}
)

@automation.register_action(
    "usbuvc_custom.start_stream",
    UsbUvcStartStreamAction,
    USBUVC_START_STREAM_ACTION_SCHEMA,
    synchronous=True,
)
async def usbuvc_custom_start_stream_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_action(
    "usbuvc_custom.stop_stream",
    UsbUvcStopStreamAction,
    USBUVC_STOP_STREAM_ACTION_SCHEMA,
    synchronous=True,
)
async def usbuvc_custom_stop_stream_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


async def to_code(config):
    cg.add_define("USE_CAMERA")
    var = cg.new_Pvariable(config[CONF_ID])
    await setup_entity(var, config, "camera")
    await cg.register_component(var, config)

    add_idf_component(name="espressif/esp_new_jpeg", ref="1.0.2")
    if len(config["cameras"]) == 2:
        add_idf_sdkconfig_option("CONFIG_USB_HOST_HUBS_SUPPORTED", True)
    if "camera_switch" in config:
        source = await switch_core.new_switch(config["camera_switch"])
        cg.add(source.set_camera(var))
    for index, camera in enumerate(config["cameras"]):
        cg.add(var.set_source(index, camera["vid"], camera["pid"],
                              camera["uvc_stream_index"], camera["address"]))
    if "output_mode" in config:
        await register_output_mode(var, config["output_mode"])
    if config["local_preview"]:
        cg.add_define("USE_UVC_LOCAL_PREVIEW")
    else:
        dither = await cg.get_variable(config["dither_id"])
        server = await cg.get_variable(config["server_id"])
        cg.add(var.configure(dither, server, config["jpeg_quality"], config["mono_400_jpeg"]))
    cg.add(var.set_resolution(480, 320))
    cg.add(var.set_fps(config[CONF_FPS]))

    for index, fps in enumerate(mode_rates(config)):
        cg.add(var.set_mode_rate(index, math.ceil(1000 / fps), fps))
    if config[CONF_IDLE_FRAMERATE] == 0:
        cg.add(var.set_idle_update_interval(0))
    else:
        cg.add(var.set_idle_update_interval(int(1000 / config[CONF_IDLE_FRAMERATE])))

    cg.add(var.set_frame_buffer_count(config[CONF_FRAME_BUFFER_COUNT]))
    cg.add(var.set_urb_count(config[CONF_URB_COUNT]))
    cg.add(var.set_urb_size(config[CONF_URB_SIZE]))
    cg.add(var.set_frame_size_max(config[CONF_FRAME_SIZE_MAX]))
    if "idle_timeout" in config:
        cg.add(var.set_idle_timeout(config["idle_timeout"].total_milliseconds))
    cg.add(var.set_start_streaming_at_init(config[CONF_START_STREAMING]))
    cg.add(var.set_downsampling_factor(config[CONF_DOWNSAMPLING_FACTOR]))
    cg.add(var.set_connect_timeout(config[CONF_CONNECT_TIMEOUT].total_milliseconds))
    # transfer_max_size -> injecté dans sdkconfig via add_idf_sdkconfig_option
    # Evite de devoir mettre CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE manuellement
    if config[CONF_TRANSFER_MAX_SIZE] > 0:
        add_idf_sdkconfig_option(
            "CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE",
            config[CONF_TRANSFER_MAX_SIZE],
        )

    add_idf_component(
       name="espressif/usb_host_uvc",
       ref="2.6.1",
    )

    cg.add_platformio_option(
        "build_flags",
        ["-I${PROJECT_DIR}/managed_components/espressif__usb_host_uvc/include"],
    )

    for conf in config.get(CONF_ON_STREAM_START, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)

    for conf in config.get(CONF_ON_STREAM_STOP, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)

    for conf in config.get(CONF_ON_IMAGE, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(
            trigger, [(UsbUvcCameraImageData, "image")], conf
        )


def mode_rates(config):
    default = config[CONF_MAX_FRAMERATE]
    return [default, config.get("color_126_framerate", default), config.get("mono_400_framerate", default)]


async def register_output_mode(camera, config):
    rates = mode_rates(CORE.config["usbuvc_custom"])
    options = [f"{name} ({fps:g} FPS)" for name, fps in zip(MODES, rates)]
    mode = await select_core.new_select(config, options=options)
    cg.add(mode.configure(camera, MODES.index(config["initial_option"])))
