import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import pins
from esphome.components import sensor, binary_sensor, switch, number, text_sensor
from esphome.const import (
    CONF_ID,
    DEVICE_CLASS_TEMPERATURE,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
    ENTITY_CATEGORY_CONFIG,
    ENTITY_CATEGORY_DIAGNOSTIC,
)

try:
    from esphome.components import esp32_rmt
except ImportError:
    esp32_rmt = None

AUTO_LOAD = ["sensor", "binary_sensor", "switch", "number", "text_sensor"]
MULTI_CONF = False

avenli_ns = cg.esphome_ns.namespace("avenli_bus_v4")
AvenliBusV4 = avenli_ns.class_("AvenliBusV4", cg.Component)
AvenliControlSwitchV4 = avenli_ns.class_("AvenliControlSwitchV4", switch.Switch)
AvenliSetpointNumberV4 = avenli_ns.class_("AvenliSetpointNumberV4", number.Number)

CONF_DISPLAY_BUS_PIN = "display_bus_pin"
CONF_MAINBOARD_BUS_PIN = "mainboard_bus_pin"
CONF_BRIDGE_ENABLED = "bridge_enabled"
CONF_BRIDGE_DISPLAY_TO_MAINBOARD = "bridge_display_to_mainboard"
CONF_BRIDGE_MAINBOARD_TO_DISPLAY = "bridge_mainboard_to_display"
CONF_DEBUG_LEVEL = "debug_level"
CONF_MAX_SETPOINT = "max_setpoint"
CONF_MIN_SETPOINT = "min_setpoint"
CONF_COMMAND_MODE = "command_mode"
CONF_PROTOCOL_VARIANT = "protocol_variant"
CONF_CURRENT_TEMPERATURE = "current_temperature"
CONF_SETPOINT = "setpoint"
CONF_PUMP_ACTIVE = "pump_active"
CONF_BUBBLES_ACTIVE = "bubbles_active"
CONF_HEATER_ACTIVE = "heater_active"
CONF_PUMP_CONTROL = "pump_control"
CONF_BUBBLES_CONTROL = "bubbles_control"
CONF_HEATER_CONTROL = "heater_control"
CONF_CONTROL_ENABLED = "control_enabled"
CONF_SETPOINT_CONTROL = "setpoint_control"
CONF_MAINBOARD_FAULT_CANDIDATE = "mainboard_fault_candidate"
CONF_MAINBOARD_FAULT_CODE = "mainboard_fault_code"
CONF_MAINBOARD_FAULT_RAW = "mainboard_fault_raw"
MAINBOARD_FRAME_FIELDS = ("mainboard_c_frame", "mainboard_f_frame")

FN_PUMP, FN_BUBBLES, FN_HEATER, FN_CONTROL = 0, 1, 2, 10

COMMAND_MODES = {"level": 0, "toggle": 1}
PROTOCOL_VARIANTS = {"legacy": 0, "alternate": 1, "auto": 2}
RAW_FRAMES = ("panel", "main_c", "main_f")
RAW_BYTE_FIELDS = {
    cv.Optional(f"{prefix}_byte{i}"): sensor.sensor_schema(
        accuracy_decimals=0, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
    )
    for prefix in RAW_FRAMES
    for i in range(4)
}


def _check_setpoints(config):
    if config[CONF_MIN_SETPOINT] > config[CONF_MAX_SETPOINT]:
        raise cv.Invalid("min_setpoint must be <= max_setpoint")
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(AvenliBusV4),
            cv.Required(CONF_DISPLAY_BUS_PIN): pins.internal_gpio_input_pin_schema,
            cv.Required(CONF_MAINBOARD_BUS_PIN): pins.internal_gpio_input_pin_schema,
            cv.Optional(CONF_BRIDGE_ENABLED, default=True): cv.boolean,
            cv.Optional(CONF_BRIDGE_DISPLAY_TO_MAINBOARD, default=True): cv.boolean,
            cv.Optional(CONF_BRIDGE_MAINBOARD_TO_DISPLAY, default=True): cv.boolean,
            cv.Optional(CONF_DEBUG_LEVEL, default=2): cv.int_range(min=0, max=3),
            # Hard ceiling 42 C in both YAML and firmware.
            cv.Optional(CONF_MAX_SETPOINT, default=40): cv.int_range(min=20, max=42),
            cv.Optional(CONF_MIN_SETPOINT, default=20): cv.int_range(min=10, max=42),
            cv.Optional(CONF_COMMAND_MODE, default="level"): cv.enum(COMMAND_MODES, lower=True),
            cv.Optional(CONF_PROTOCOL_VARIANT, default="auto"): cv.enum(PROTOCOL_VARIANTS, lower=True),
            **RAW_BYTE_FIELDS,
            **{
                cv.Optional(key): text_sensor.text_sensor_schema(
                    entity_category=ENTITY_CATEGORY_DIAGNOSTIC
                )
                for key in MAINBOARD_FRAME_FIELDS
            },
            cv.Optional(CONF_MAINBOARD_FAULT_CODE): text_sensor.text_sensor_schema(
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
                icon="mdi:alert-circle-outline",
            ),
            cv.Optional(CONF_MAINBOARD_FAULT_RAW): sensor.sensor_schema(
                accuracy_decimals=0, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            cv.Optional(CONF_MAINBOARD_FAULT_CANDIDATE): text_sensor.text_sensor_schema(
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
                icon="mdi:alert-circle-outline",
            ),
            cv.Optional(CONF_CURRENT_TEMPERATURE): sensor.sensor_schema(
                unit_of_measurement=UNIT_CELSIUS,
                accuracy_decimals=0,
                device_class=DEVICE_CLASS_TEMPERATURE,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_SETPOINT): sensor.sensor_schema(
                unit_of_measurement=UNIT_CELSIUS,
                accuracy_decimals=0,
                device_class=DEVICE_CLASS_TEMPERATURE,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_PUMP_ACTIVE): binary_sensor.binary_sensor_schema(),
            cv.Optional(CONF_BUBBLES_ACTIVE): binary_sensor.binary_sensor_schema(),
            cv.Optional(CONF_HEATER_ACTIVE): binary_sensor.binary_sensor_schema(),
            cv.Optional(CONF_PUMP_CONTROL): switch.switch_schema(AvenliControlSwitchV4),
            cv.Optional(CONF_BUBBLES_CONTROL): switch.switch_schema(AvenliControlSwitchV4),
            cv.Optional(CONF_HEATER_CONTROL): switch.switch_schema(AvenliControlSwitchV4),
            cv.Optional(CONF_CONTROL_ENABLED): switch.switch_schema(
                AvenliControlSwitchV4, entity_category=ENTITY_CATEGORY_CONFIG
            ),
            cv.Optional(CONF_SETPOINT_CONTROL): number.number_schema(
                AvenliSetpointNumberV4,
                unit_of_measurement=UNIT_CELSIUS,
                device_class=DEVICE_CLASS_TEMPERATURE,
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _check_setpoints,
)


# Recent ESPHome versions can validate fixed-size channels together with
# other RMT users (e.g. the RGB LED). Older releases lack this helper.
_HAS_RMT_VALIDATOR = hasattr(esp32_rmt, "request_rmt_channels")
if _HAS_RMT_VALIDATOR:
    CONFIG_SCHEMA = cv.All(
        CONFIG_SCHEMA, esp32_rmt.request_rmt_channels([("TX", 1)], 801.0)
    )
    FINAL_VALIDATE_SCHEMA = esp32_rmt.final_validate_rmt_channels


async def to_code(config):
    from esphome.components import esp32
    if hasattr(esp32, "include_builtin_idf_component"):
        esp32.include_builtin_idf_component("esp_driver_rmt")

    # GPIO masking in the ISR must remain callable with flash cache off.
    esp32.add_idf_sdkconfig_option("CONFIG_GPIO_CTRL_FUNC_IN_IRAM", True)

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    if _HAS_RMT_VALIDATOR:
        esp32_rmt.register_rmt_channel(config)
    cg.add(var.set_display_bus_pin(await cg.gpio_pin_expression(config[CONF_DISPLAY_BUS_PIN])))
    cg.add(var.set_mainboard_bus_pin(await cg.gpio_pin_expression(config[CONF_MAINBOARD_BUS_PIN])))
    cg.add(var.set_bridge_enabled(config[CONF_BRIDGE_ENABLED]))
    cg.add(var.set_bridge_display_to_mainboard(config[CONF_BRIDGE_DISPLAY_TO_MAINBOARD]))
    cg.add(var.set_bridge_mainboard_to_display(config[CONF_BRIDGE_MAINBOARD_TO_DISPLAY]))
    cg.add(var.set_debug_level(config[CONF_DEBUG_LEVEL]))
    cg.add(var.set_max_setpoint(config[CONF_MAX_SETPOINT]))
    cg.add(var.set_min_setpoint(config[CONF_MIN_SETPOINT]))
    cg.add(var.set_command_mode(config[CONF_COMMAND_MODE]))
    cg.add(var.set_protocol_variant(config[CONF_PROTOCOL_VARIANT]))

    for frame, prefix in enumerate(RAW_FRAMES):
        for i in range(4):
            key = f"{prefix}_byte{i}"
            if key in config:
                s = await sensor.new_sensor(config[key])
                cg.add(var.set_raw_byte_sensor(frame, i, s))

    for index, key in enumerate(MAINBOARD_FRAME_FIELDS):
        if key in config:
            s = await text_sensor.new_text_sensor(config[key])
            cg.add(var.set_mainboard_frame_sensor(index, s))
    if CONF_MAINBOARD_FAULT_CANDIDATE in config:
        s = await text_sensor.new_text_sensor(config[CONF_MAINBOARD_FAULT_CANDIDATE])
        cg.add(var.set_mainboard_fault_candidate_sensor(s))

    if CONF_MAINBOARD_FAULT_CODE in config:
        s = await text_sensor.new_text_sensor(config[CONF_MAINBOARD_FAULT_CODE])
        cg.add(var.set_mainboard_fault_code_sensor(s))
    if CONF_MAINBOARD_FAULT_RAW in config:
        s = await sensor.new_sensor(config[CONF_MAINBOARD_FAULT_RAW])
        cg.add(var.set_mainboard_fault_raw_sensor(s))

    if CONF_CURRENT_TEMPERATURE in config:
        s = await sensor.new_sensor(config[CONF_CURRENT_TEMPERATURE])
        cg.add(var.set_current_temperature_sensor(s))
    if CONF_SETPOINT in config:
        s = await sensor.new_sensor(config[CONF_SETPOINT])
        cg.add(var.set_setpoint_sensor(s))
    if CONF_PUMP_ACTIVE in config:
        s = await binary_sensor.new_binary_sensor(config[CONF_PUMP_ACTIVE])
        cg.add(var.set_pump_sensor(s))
    if CONF_BUBBLES_ACTIVE in config:
        s = await binary_sensor.new_binary_sensor(config[CONF_BUBBLES_ACTIVE])
        cg.add(var.set_bubbles_sensor(s))
    if CONF_HEATER_ACTIVE in config:
        s = await binary_sensor.new_binary_sensor(config[CONF_HEATER_ACTIVE])
        cg.add(var.set_heater_sensor(s))

    for key, function in (
        (CONF_PUMP_CONTROL, FN_PUMP),
        (CONF_BUBBLES_CONTROL, FN_BUBBLES),
        (CONF_HEATER_CONTROL, FN_HEATER),
        (CONF_CONTROL_ENABLED, FN_CONTROL),
    ):
        if key in config:
            sw = await switch.new_switch(config[key])
            cg.add(sw.set_parent(var))
            cg.add(sw.set_function(function))
            cg.add(var.set_control_switch(function, sw))

    if CONF_SETPOINT_CONTROL in config:
        n = await number.new_number(
            config[CONF_SETPOINT_CONTROL],
            min_value=config[CONF_MIN_SETPOINT],
            max_value=config[CONF_MAX_SETPOINT],
            step=1,
        )
        cg.add(n.set_parent(var))
        cg.add(var.set_setpoint_number(n))
