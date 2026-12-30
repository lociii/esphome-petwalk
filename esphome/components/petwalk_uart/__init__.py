import esphome.codegen as cg
from esphome.components import uart
import esphome.config_validation as cv
from esphome.const import CONF_ID

DEPENDENCIES = ["uart"]

CONF_QUERY_ONLY = "query_only"

petwalk_ns = cg.esphome_ns.namespace("petwalk_uart")
PetwalkUart = petwalk_ns.class_("PetwalkUart", cg.Component, uart.UARTDevice)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(PetwalkUart),
            cv.Optional(CONF_QUERY_ONLY, default=True): cv.boolean,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "petwalk_uart",
    baud_rate=19200,
    require_tx=True,
    require_rx=True,
    data_bits=8,
    parity="NONE",
    stop_bits=1,
)


async def to_code(config):
    door = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(door, config)
    await uart.register_uart_device(door, config)
    cg.add(door.set_query_only(config[CONF_QUERY_ONLY]))
