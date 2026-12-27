# ESPHome setup for petWALK pet doors

[!NOTE]
This is an independent, unofficial project and is not affiliated with, endorsed by, or supported by either petWALK or the ESPHome project.

[!IMPORTANT]
The protocol analysis and source code of this project is provided "AS IS", without warranty of any kind. Use of them are entirely at your own risk. To the extent permitted by applicable law, the authors and contributors accept no responsibility or liability for any damage, loss, injury or other consequences arising from their use, modification or distribution.

[!IMPORTANT]
Any commercialization of the findings and conclusions in this repository are NOT endorsed. \
petWALK doors are great products. Support their company!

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

## Legal remarks

As of 2026-12-27

`petWALK` is a registered trademark of the Petwalk Solutions GmbH, Josef Huber Straße 6 Top 1, 2620 Ternitz, Austria. \
`ESPHome` is a registered trademark of the Open Home Foundation, Grabenstrasse 25, 6340 Baar, Switzerland