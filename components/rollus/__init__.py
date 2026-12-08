import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import button, cover, number
from esphome.const import (
    CONF_CHANNEL,
    CONF_CLOSE_DURATION,
    CONF_DEVICE_CLASS,
    CONF_DISABLED_BY_DEFAULT,
    CONF_ENTITY_CATEGORY,
    CONF_ICON,
    CONF_ID,
    CONF_MODE,
    CONF_NAME,
    CONF_OPEN_DURATION,
    CONF_UNIT_OF_MEASUREMENT,
    DEVICE_CLASS_DURATION,
    UNIT_SECOND,
)

AUTO_LOAD = ["cover", "number", "button"]

CONF_SHUTTERS = "shutters"
CONF_NR = "nr"
CONF_SERIAL = "serial"
CONF_OPEN_TIME_ID = "open_time_id"
CONF_CLOSE_TIME_ID = "close_time_id"
CONF_PROG_BUTTON_ID = "prog_button_id"

rollus_ns = cg.esphome_ns.namespace("rollus_comp")
RollusHub = rollus_ns.class_("RollusHub", cg.Component)
RollusCover = rollus_ns.class_("RollusCover", cover.Cover, cg.Component)
RollusDurationNumber = rollus_ns.class_("RollusDurationNumber", number.Number, cg.Component)
RollusProgButton = rollus_ns.class_("RollusProgButton", button.Button)

SHUTTER_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_NR): cv.int_range(min=0, max=255),
        cv.Required(CONF_ID): cv.declare_id(RollusCover),
        cv.Required(CONF_NAME): cv.string,
        cv.Required(CONF_SERIAL): cv.hex_uint16_t,
        cv.Required(CONF_CHANNEL): cv.hex_uint8_t,
        cv.Optional(CONF_OPEN_DURATION, default="30s"): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_CLOSE_DURATION, default="30s"): cv.positive_time_period_milliseconds,
        cv.GenerateID(CONF_OPEN_TIME_ID): cv.declare_id(RollusDurationNumber),
        cv.GenerateID(CONF_CLOSE_TIME_ID): cv.declare_id(RollusDurationNumber),
        cv.GenerateID(CONF_PROG_BUTTON_ID): cv.declare_id(RollusProgButton),
    }
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(RollusHub),
        cv.Required(CONF_SHUTTERS): cv.ensure_list(SHUTTER_SCHEMA),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    hub = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(hub, config)

    entity_cat_config = cv.entity_category("config")
    entity_cat_diagnostic = cv.entity_category("diagnostic")
    box_mode = number.NUMBER_MODES["BOX"]

    for sh in config[CONF_SHUTTERS]:
        nr = sh[CONF_NR]
        name = sh[CONF_NAME]
        open_ms = sh[CONF_OPEN_DURATION].total_milliseconds
        close_ms = sh[CONF_CLOSE_DURATION].total_milliseconds

        # 1. Cover entity
        cov_cfg = {
            CONF_ID: sh[CONF_ID],
            CONF_NAME: name,
            CONF_DEVICE_CLASS: "shutter",
            CONF_DISABLED_BY_DEFAULT: False,
        }
        cov_var = await cover.new_cover(cov_cfg)
        await cg.register_component(cov_var, cov_cfg)
        cg.add(cov_var.set_shutter_config(nr, sh[CONF_SERIAL], sh[CONF_CHANNEL]))
        cg.add(cov_var.set_open_duration(open_ms))
        cg.add(cov_var.set_close_duration(close_ms))

        # 2. Open duration number entity
        open_num_cfg = {
            CONF_ID: sh[CONF_OPEN_TIME_ID],
            CONF_NAME: f"{name} Fahrzeit Öffnen",
            CONF_ENTITY_CATEGORY: entity_cat_config,
            CONF_ICON: "mdi:timer-outline",
            CONF_DEVICE_CLASS: DEVICE_CLASS_DURATION,
            CONF_UNIT_OF_MEASUREMENT: UNIT_SECOND,
            CONF_MODE: box_mode,
            CONF_DISABLED_BY_DEFAULT: False,
        }
        open_num_var = await number.new_number(open_num_cfg, min_value=5, max_value=120, step=1)
        await cg.register_component(open_num_var, open_num_cfg)
        cg.add(open_num_var.set_cover(cov_var))
        cg.add(open_num_var.set_is_open(True))
        cg.add(open_num_var.set_initial_value(round(open_ms / 1000.0)))

        # 3. Close duration number entity
        close_num_cfg = {
            CONF_ID: sh[CONF_CLOSE_TIME_ID],
            CONF_NAME: f"{name} Fahrzeit Schließen",
            CONF_ENTITY_CATEGORY: entity_cat_config,
            CONF_ICON: "mdi:timer-outline",
            CONF_DEVICE_CLASS: DEVICE_CLASS_DURATION,
            CONF_UNIT_OF_MEASUREMENT: UNIT_SECOND,
            CONF_MODE: box_mode,
            CONF_DISABLED_BY_DEFAULT: False,
        }
        close_num_var = await number.new_number(close_num_cfg, min_value=5, max_value=120, step=1)
        await cg.register_component(close_num_var, close_num_cfg)
        cg.add(close_num_var.set_cover(cov_var))
        cg.add(close_num_var.set_is_open(False))
        cg.add(close_num_var.set_initial_value(round(close_ms / 1000.0)))

        # 4. Diagnostic PROG button entity
        prog_btn_cfg = {
            CONF_ID: sh[CONF_PROG_BUTTON_ID],
            CONF_NAME: f"{name} Programmieren",
            CONF_ENTITY_CATEGORY: entity_cat_diagnostic,
            CONF_ICON: "mdi:cog-sync",
            CONF_DISABLED_BY_DEFAULT: False,
        }
        prog_btn_var = await button.new_button(prog_btn_cfg)
        cg.add(prog_btn_var.set_shutter_nr(nr))
