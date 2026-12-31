# ESPHome setup for petWALK pet doors

> [!NOTE]
> This is an independent, unofficial project and is not affiliated with, endorsed by, or supported by either petWALK or the ESPHome project.

> [!WARNING]
> The protocol analysis and source code of this project is provided "AS IS", without warranty of any kind. Use of them are entirely at your own risk. To the extent permitted by applicable law, the authors and contributors accept no responsibility or liability for any damage, loss, injury or other consequences arising from their use, modification or distribution.
> 
> Connecting third-party hardware to your petWALK pet door without prior approval from the manufacturer is prohibited by the [official petWALK installation manual](https://cdn.shopify.com/s/files/1/0624/2517/0098/files/Installation-Manual-4.2-EN_web.pdf) and may affect  your warranty coverage.
> Any damage resulting from the use of this project may be excluded from warranty coverage. Use at your own risk.

> [!IMPORTANT]
> Any commercialization of the findings and conclusions in this repository are NOT endorsed. \
> petWALK doors are great products. Support their company!

## petWALK doors

petWALK pet doors are probably the most advanced pet doors on the market as of today (end of 2026). \
They are basically small, motorized doors with proper mushroom head locking pins. \
These doors are extremely solid and have a great insulation value of 0.811 W/(m²K).

Check them out at https://petwalk.at/en/

## Why this project exists

petWALK sells the [petWALK.control module](https://petwalk.at/en/products/petwalk-control-zubehor) which allows remote control of the door using a smartphone app. However, this module relies on their cloud services and only offers a [very minimalistic local control API](https://control.petwalk.solutions/doc/api/).

As we prefer to not rely on cloud services to control devices we paid a lot of money for, we decided to build our own control unit.

## How we reverse engineered it

Firstly, we determined what connections go to the original petWALK.control module. There are two connectors from the door. A two pin connector carrying 24V DC and ground and a four pin connector with three wires connected that carries two times 3.3V and ground. The fourth pin is not connected at all.

This instantly let to the assumption that we're dealing with UART. \
The assumption was quickly verified with a [USB logic analyzer](https://www.amazon.de/dp/B09BTT94PC) (not an affiliate link) and [PulseView](https://sigrok.org/wiki/PulseView). Once all connection parameters where established, I could start reverse engineering the protocol with the help of an AI agent (OpenAI ChatGPT 6.2 Sol in this case).

As soon as all events were captured and properly labelled, the agent could easily reverse engineer the protocol. A full description is available in the [protocol documentation](./PROTOCOL.md).

## ESPHome configuration

Copy [`esphome/petwalk.yaml`](./esphome/petwalk.yaml) into your ESPHome configuration directory. It fetches the petWALK package and UART component from GitHub. Use ESPHome 2026.12 or newer and add `wifi_ssid`, `wifi_password`, and `api_encryption_key` to your ESPHome `secrets.yaml`. The example uses a classic ESP32 DevKit (`esp32dev`).

To add petWALK to an existing ESPHome node, merge this into its YAML and keep its existing board, network, and API configuration:

```yaml
substitutions:
  petwalk_ref: main
  petwalk_rx_pin: GPIO43
  petwalk_tx_pin: GPIO44

packages:
  petwalk:
    url: https://github.com/lociii/esphome-petwalk.git
    ref: ${petwalk_ref}
    refresh: always
    files: [esphome/petwalk-package.yaml]
```

Set `petwalk_ref` to a tag or commit that contains the package to pin both the YAML and the UART component to that revision. If your node already defines a UART, use list syntax under `uart:` so ESPHome can merge it with the package's UART.

With the original petWALK.control disconnected, connect door data pin 3 (TX) to ESP32 GPIO44 (RX), data pin 4 (RX) to GPIO43 (TX), and data pin 2 (GND) to ESP32 GND. Check the [connector orientation and power notes](./PROTOCOL.md#1-hardware-and-connector-pinout) first. Use a regulated supply; the door's 24 V must never go directly to the ESP32.

Check that **Door UART connected** is on and **Door position** follows the door's native controls. The dusk and rain controls change settings; they do not measure light or detect rain. A reported RFID opening direction does not establish that a pet passed through.

The Open/Close cover and controls are available as soon as the device is added. They read the current value before writing and verify changes by reading them back. Setting switches retain the last confirmed state during a UART outage; **Door UART connected** indicates whether the door is responding. Use **Last setting request** to check the result before changing another setting. Schedule controls accept whole minutes; set seconds to `00`.

**Synchronize door clock** sends Home Assistant time as local seconds since midnight when pressed. If ESPHome's inferred timezone differs from the door's, set `timezone` on the `petwalk_clock_time` time source. **Last setting request** reports the acknowledgment; check the door display because the protocol has no confirmed clock readback.

The **12-hour clock flag** control verifies the flag only. Some firmware may require an additional step to update the physical display.

The cover sends at most one toggle per action after checking the current endpoint. It retains its last endpoint during movement or a link loss; use **Door position** for live status.

## What it looks like

![petWALK controls in Home Assistant](./screenshot.png)

## Legal remarks

As of 2026-12-27

`petWALK` is a registered trademark of the Petwalk Solutions GmbH, Josef Huber Straße 6 Top 1, 2620 Ternitz, Austria. \
`ESPHome` is a registered trademark of the Open Home Foundation, Grabenstrasse 25, 6340 Baar, Switzerland
