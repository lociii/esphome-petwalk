# petWALK.control — UART interface and protocol reference

**Document version:** 1.0  
**Protocol analysis baseline:** revision 1.7  
**Date:** 2026-12-27  
**Scope:** Electrical interface and application-layer protocol between the original petWALK.control module and the door's main controller.

This is an independently reverse-engineered specification, not an official Petwalk electrical or protocol specification. It is intended for embedded developers, hardware integrators and contributors implementing a local replacement for the connectivity module. The door's motor controller and native safety functions remain in place. \
The authors of this documentation do not endorse any commercial use of their findings.

## Contents

1. [Hardware and connector pinout](#1-hardware-and-connector-pinout)
2. [UART transport and framing](#2-uart-transport-and-framing)
3. [Complete command inventory](#3-complete-command-inventory)
4. [Door status and movement](#4-door-status-and-movement)
5. [Feature flags](#5-feature-flags)
6. [Indexed configuration](#6-indexed-configuration)
7. [Clock and schedule handling](#7-clock-and-schedule-handling)
8. [RFID and opening-event handling](#8-rfid-and-opening-event-handling)
9. [Startup and version identification](#9-startup-and-version-identification)
10. [Unresolved commands](#10-unresolved-commands)
11. [Client implementation guidance](#11-client-implementation-guidance)
12. [Evidence, coverage and reproduction](#12-evidence-coverage-and-reproduction)

### Evidence notation

- **Observed:** directly established by packet captures and correlated actions or readback.
- **User-confirmed:** verified or specified by the hardware owner; not necessarily exercised at every value over UART.
- **Provisional:** supported by correlation, but exact semantics or applicability remain uncertain.
- **Unknown:** framing is established, but the operation's meaning is not.

All hexadecimal byte sequences below are complete frames unless explicitly indicated. Numeric payloads are unsigned 32-bit big-endian integers unless specified otherwise. Decimal values are written without a `0x` prefix.

## 1. Hardware and connector pinout

The control module has two connections to the main controller: a two-pin power connector at the top in the original PCB front-view photograph, and a four-position data connector on the left. Pin numbering and left/right labels below follow the measurement orientation used by the owner; do not infer a keyed plug's orientation or a different PCB revision from this description.

### 1.1 Power connector

| Position (front-view measurement orientation) | Net | Measured voltage relative to ground |
|---|---|---:|
| Left | Ground (GND) | 0 V |
| Right | Supply input | +24 V DC |

Continuity was observed between the left power pin and data pin 2. Supply current capacity, available connector power, ripple/transients, and reverse-polarity tolerance have not been characterized.

### 1.2 Data connector

| Pin | Signal from door perspective | Signal from control module perspective | Logic analyzer | Proposed ESP32 connection |
|---:|---|---|---|---|
| 1 | NC (not connected) | NC | — | Leave disconnected |
| 2 | GND | GND | Common ground | GND |
| 3 | TX | RX | CH2 / D2 | RX (example GPIO44) |
| 4 | RX | TX | CH0 / D0 | TX (example GPIO43) |

Measured DC levels relative to confirmed GND:

| Data pin | Connected, door powered | control module side, data cable disconnected | Door cable side, data cable disconnected |
|---:|---:|---:|---:|
| 1 | Not measured; reported NC | Not measured | Not measured |
| 2 | Ground | Ground reference | Ground reference |
| 3 | 3.3 V | 3.3 V | 3.3 V |
| 4 | 3.3 V | 3.3 V | 0.3 V |

No continuity to the supply voltage was reported for the data pins; no useful resistance values were obtained. The static levels are consistent with a 3.3 V idle-high UART. They do not independently establish output-driver topology, pull resistors, transient amplitudes, or logic-level tolerance. The signal directions are established by the decoded request–response traffic.

```text
              Main door controller         Connectivity replacement

Data pin 3    TX (D2)  ------------------> RX  (e.g. GPIO44)
Data pin 4    RX (D0)  <------------------ TX  (e.g. GPIO43)
Data pin 2    GND      ------------------- GND
Data pin 1    NC                           NC

Power cable   +24 V / GND ---- suitable DC/DC converter ---- ESP32 supply*
```

*The ESP32-WROOM-32 DevKit pin choices are examples, not mandatory. Verify the exact board's input voltage and pin assignments, supply capacity and suitable conversion/protection. Do not apply 24 V to an ESP32 or its GPIO pins. For initial tests, use a suitable separately regulated supply and common signal ground, with backfeeding prevented. Disconnect power before changing connectors. Never allow the control module and replacement to drive the same UART simultaneously. Connector series, mating housing, pin pitch and electrical protection remain unidentified.

## 2. UART transport and framing

### 2.1 Serial layer

| Property | Value |
|---|---|
| Baud rate | 19,200 baud |
| Framing | 8 data bits, no parity, 1 stop bit (8N1) |
| Signal polarity | Non-inverted, idle high |
| UART bit order | Least-significant bit first within each byte |
| Request direction | control module → door, data pin 4 / analyzer D0 |
| Reply direction | Door → control module, data pin 3 / analyzer D2 |
| Application payload byte order | Big-endian for observed multibyte numeric fields |
| Flow control | No separate flow-control signals observed |
| Transaction model | Client-initiated request followed by reply with matching command ID |

All 4,320 complete pairs have matching request and response IDs. No unsolicited event frame or separate synchronization byte was identified. Authentication or encryption was not observed on this captured serial traffic; this is not a proof that no startup requirements exist.

### 2.2 Message format

```text
Offset       0          1          2 ... N+1        N+2
Field        CMD        LEN        PAYLOAD          CHECKSUM
Size         1 byte     1 byte     N bytes          1 byte
```

`LEN` counts payload bytes only. The total frame length is `LEN + 3`. Both requests and responses use the same structure. Observed payload lengths are 0, 1, 4, 8, 17 and 22 bytes. The two version queries return NUL-terminated ASCII strings; the longer lengths are observed values, not a requirement for every firmware version.

Checksum algorithm:

```text
CHECKSUM = (CMD + LEN + sum(PAYLOAD_BYTES)) & 0xFF
```

The checksum is an unsigned additive byte sum, not a CRC, complement or XOR. It detects corruption imperfectly and does not authenticate messages.

Reference implementation (Python):

```python
def encode(cmd: int, payload: bytes = b"") -> bytes:
    if not 0 <= cmd <= 255 or len(payload) > 255:
        raise ValueError("Invalid command or payload length")
    body = bytes((cmd, len(payload))) + payload
    return body + bytes((sum(body) & 0xFF,))

def decode(frame: bytes) -> tuple[int, bytes]:
    if len(frame) < 3 or len(frame) != frame[1] + 3:
        raise ValueError("Invalid frame length")
    if (sum(frame[:-1]) & 0xFF) != frame[-1]:
        raise ValueError("Invalid checksum")
    return frame[0], frame[2:-1]

def u32(value: int) -> bytes:
    return value.to_bytes(4, "big")

assert encode(0x44) == bytes.fromhex("44 00 44")
assert encode(0x51, u32(0x36)) == bytes.fromhex("51 04 00 00 00 36 8B")
assert decode(bytes.fromhex("44 04 00 00 00 01 49")) == (0x44, u32(1))
```

### 2.3 Timing

- Nominal byte transmission time: 10 bits / 19,200 ≈ 520.83 µs.
- Observed median request-end to response-start: approximately 0.125 ms.
- Observed turnaround range: approximately 0.063–30.838 ms.
- Minimum observed idle interval from response completion to next request: approximately 6.05 ms, estimated from nominal wire time.
- Original module normally repeats polling bursts every 2–3 seconds.

These are measurements, not guaranteed protocol deadlines. An implementation should parse by length, validate the checksum and expected ID, use a bounded response timeout and avoid overlapping transactions. The offline decoder groups bytes using a gap threshold of 2 ms between byte starts; do not use that threshold as the only framing rule in a live client.

## 3. Complete command inventory

All 23 command IDs observed in at least one valid request–response pair are included, in ascending hexadecimal order. Payload lengths exclude the three framing bytes. The counts apply to the captured dataset, not to independent tests of every semantic function.

| ID | Purpose | Access | TX len | RX len | Valid pairs | Evidence |
| --- | --- | --- | --- | --- | --- | --- |
| `0x00` | Bootloader version | Query | 0 | 22 | 4 | Observed |
| `0x01` | Firmware version | Query | 0 | 17 | 1 | Observed |
| `0x24` | Clock synchronization | Write | 4 | 0 | 11 | Provisional encoding |
| `0x26` | Unknown | Unclassified | 0 | 4 | 5 | Unknown |
| `0x2F` | Unknown | Unclassified | 0 | 4 | 6 | Unknown |
| `0x44` | Door position | Query | 0 | 4 | 244 | Observed |
| `0x51` | Button emulation / toggles | Action | 4 | 4 | 12 | Partially decoded |
| `0x56` | Recognized RFID slot | Query | 0 | 4 | 4 | Observed; slot semantics user-confirmed |
| `0x58` | Candidate RFID slot registration/activation flag | Query-like | 4 | 4 | 383 | Provisional |
| `0x6D` | Feature bitmask | Query | 0 | 4 | 293 | Observed |
| `0x6E` | Selected feature value | Query | 4 | 4 | 2327 | Partially decoded |
| `0x6F` | Set feature mask bits | Write | 4 | 4 | 19 | Observed |
| `0x70` | Clear feature mask bits | Write | 4 | 4 | 16 | Observed |
| `0x71` | Operating mode | Query | 0 | 4 | 198 | Observed |
| `0x72` | Unknown indexed value | Query-like | 4 | 4 | 218 | Unknown |
| `0x74` | Opening-event code | Query | 0 | 4 | 7 | Observed; RFID direction user-confirmed |
| `0x7C` | Unknown | Unclassified | 4 | 4 | 20 | Unknown |
| `0x8B` | Unknown | Unclassified | 0 | 4 | 4 | Unknown |
| `0x8C` | Unknown | Unclassified | 4 | 4 | 4 | Unknown |
| `0xA8` | Write indexed configuration | Write | 8 | 4 | 22 | Observed |
| `0xA9` | Read indexed configuration | Query | 4 | 4 | 331 | Observed |
| `0xAA` | Unknown startup command | Unclassified | 0 | 4 | 1 | Unknown |
| `0xB9` | Unknown periodic command | Unclassified | 0 | 1 | 190 | Unknown |

## 4. Door status and movement

### 4.1 `0x44` — Door position

Request: `44 00 44`. Reply payload: position code (u32).

| Code | Interpretation | Full reply |
|---:|---|---|
| 0 | Fully open | `44 04 00 00 00 00 48` |
| 1 | Fully closed | `44 04 00 00 00 01 49` |
| 2 | Intermediate / moving | `44 04 00 00 00 02 4A` |

Code 2 does not distinguish opening from closing or supply an actual angle or percentage. No stop command or arbitrary position-control command has been established.

### 4.2 `0x71` — Operating mode

Request: `71 00 71`. The two observed values are unsigned u32 `0xFFFFFFFF` (on) and `0` (off).

| Mode | Full reply |
|---|---|
| On | `71 04 FF FF FF FF 71` |
| Off | `71 04 00 00 00 00 75` |

### 4.3 `0x51` — Button emulation / toggle

Payload: u32 action code. All 12 captured actions returned `51 04 00 00 00 00 55`.

| Argument | Action | Full request |
|---|---|---|
| `0x01` | Toggle operating mode | `51 04 00 00 00 01 56` |
| `0x0C` | Clock-format-related action (exact purpose unknown) | `51 04 00 00 00 0C 61` |
| `0x36` | Toggle door movement | `51 04 00 00 00 36 8B` |

The app uses the identical movement command for open and close, not explicit set-position commands. It similarly uses one operating-mode toggle for on and off. A controller must read current state immediately before deciding whether a toggle is necessary. A zero payload in the acknowledgment correlates with accepted requests, not necessarily completed or successful motion.

In `26_app_off_on`, the off→on toggle at 0.991 s was still reported off at 1.006 s, and on at 2.712 s. The on→off toggle at 5.068 s was still on at 5.083 s, and off at 7.308 s. These polling observations bound the update time rather than precisely measuring transition latency.

Never automatically resend a toggle because an acknowledgment is missing or stale, and do not send a movement toggle while position is unknown or intermediate. Avoid assumptions about mode changes while the door is moving.

## 5. Feature flags

### 5.1 `0x6D`, `0x6F`, `0x70`

| ID | Request payload | Response payload | Function |
|---|---|---|---|
| `0x6D` | Empty | u32 feature mask | Read all feature flags |
| `0x6F` | u32 bitmask | u32 status (observed 0) | Set selected bits |
| `0x70` | u32 bitmask | u32 status (observed 0) | Clear selected bits |

Read request: `6D 00 6D`. Example for entry, exit and RFID enabled: `6D 04 00 00 00 07 78`.

Observed acknowledgments: `6F 04 00 00 00 00 73` (set) and `70 04 00 00 00 00 74` (clear).

### 5.2 Complete feature mask

Each defined bit was individually observed in write/readback recordings. General enable flags use positive logic; RFID, dusk and rain directional settings use inverted logic. "Directional control off" refers to the corresponding setting, not independently verified passage behavior under every combination of sensor conditions.

| Bit | Mask | Feature | Bit set | Bit clear | Set packet (0x6F) | Clear packet (0x70) |
| --- | --- | --- | --- | --- | --- | --- |
| 0 | `0x00000001` | Exit permission | Enabled | Disabled | `6F 04 00 00 00 01 74` | `70 04 00 00 00 01 75` |
| 1 | `0x00000002` | Entry permission | Enabled | Disabled | `6F 04 00 00 00 02 75` | `70 04 00 00 00 02 76` |
| 2 | `0x00000004` | Global RFID control | Enabled | Disabled | `6F 04 00 00 00 04 77` | `70 04 00 00 00 04 78` |
| 3 | `0x00000008` | Timer | Enabled | Disabled | `6F 04 00 00 00 08 7B` | `70 04 00 00 00 08 7C` |
| 4 | `0x00000010` | Rain sensor | Enabled | Disabled | `6F 04 00 00 00 10 83` | `70 04 00 00 00 10 84` |
| 5 | `0x00000020` | Dusk sensor | Enabled | Disabled | `6F 04 00 00 00 20 93` | `70 04 00 00 00 20 94` |
| 7 | `0x00000080` | Clock display format | 12-hour | 24-hour | `6F 04 00 00 00 80 F3` | `70 04 00 00 00 80 F4` |
| 9 | `0x00000200` | RFID entry control | Disabled | Enabled | `6F 04 00 00 02 00 75` | `70 04 00 00 02 00 76` |
| 10 | `0x00000400` | RFID exit control | Disabled | Enabled | `6F 04 00 00 04 00 77` | `70 04 00 00 04 00 78` |
| 12 | `0x00001000` | Dusk entry control | Disabled / blocked setting | Enabled / allowed setting | `6F 04 00 00 10 00 83` | `70 04 00 00 10 00 84` |
| 13 | `0x00002000` | Dusk exit control | Disabled / blocked setting | Enabled / allowed setting | `6F 04 00 00 20 00 93` | `70 04 00 00 20 00 94` |
| 14 | `0x00004000` | Rain entry control | Disabled / blocked setting | Enabled / allowed setting | `6F 04 00 00 40 00 B3` | `70 04 00 00 40 00 B4` |
| 15 | `0x00008000` | Rain exit control | Disabled / blocked setting | Enabled / allowed setting | `6F 04 00 00 80 00 F3` | `70 04 00 00 80 00 F4` |

Unassigned bits must be preserved. Only write the intended mask; do not set or clear all bits indiscriminately. Combined readbacks `0x00000003` and `0x00000007` are observed. Example directional RFID readbacks:

| Test | Before | After | Evidence |
|---|---|---|---|
| Disable RFID entry | `0x00000007` | `0x00000207` | `rfid_outside_inside_off`, 1.546 s |
| Enable RFID entry | `0x00000207` | `0x00000007` | `rfid_outside_inside_on`, 1.340 s |
| Disable RFID exit | `0x00000007` | `0x00000407` | `rfid_inside_outside_off`, 1.135 s |
| Enable RFID exit | `0x00000407` | `0x00000007` | `rfid_inside_outside_on`, 1.796 s |

The global RFID bit and general entry/exit permissions did not change. The computed mask for both directional controls off, with global RFID and passage permissions on, is `0x00000607`; this combination was not directly captured. The interaction between global activation, direction settings and motion-triggered opening requires further testing.

### 5.3 `0x6E` — Selected feature read

Request: `encode(0x6E, u32(selector))`. Reply: u32 result. Some selectors return the selected mask, others return translated values; do not treat this command as a generic bitmask operation.

| Selector | Meaning | Full request | Observed response value(s) | Valid pairs |
| --- | --- | --- | --- | --- |
| `0x0080` | Clock format | `6E 04 00 00 00 80 F2` | `0x00000000`, `0x00000080` | 11 |
| `0x0100` | Unknown | `6E 04 00 00 01 00 73` | `0x00000000` | 293 |
| `0x0200` | RFID entry | `6E 04 00 00 02 00 74` | `0x00000000`, `0x00000200` | 292 |
| `0x0400` | RFID exit | `6E 04 00 00 04 00 76` | `0x00000000`, `0x00000400` | 290 |
| `0x0800` | Unknown | `6E 04 00 00 08 00 7A` | `0xFFFFFFFF` | 289 |
| `0x1000` | Dusk entry | `6E 04 00 00 10 00 82` | `0x00000000`, `0x00000001` | 287 |
| `0x1001` | Unknown | `6E 04 00 00 10 01 83` | `0x00000000` | 6 |
| `0x2000` | Dusk exit | `6E 04 00 00 20 00 92` | `0x00000000`, `0x00000002` | 286 |
| `0x4000` | Rain entry | `6E 04 00 00 40 00 B2` | `0x00000000`, `0x00000004` | 286 |
| `0x8000` | Rain exit | `6E 04 00 00 80 00 F2` | `0x00000000`, `0x00000008` | 287 |

For RFID entry/exit, 0 means the directional control is enabled, and the respective mask means disabled. For dusk/rain directions the disabled response values are respectively 1, 2, 4 and 8; enabled is 0. Example: `6E 04 00 00 10 00 82` → `6E 04 00 00 00 01 73`. For clock format, 0 is 24-hour and 0x80 is 12-hour.

Because `0x6D` returns the complete known state in one query, use it for ordinary feature polling. A zero write acknowledgment does not guarantee that the state changed: earlier exit-on and RFID-on recordings show delayed or repeated writes. Verify all permitted writes by readback.

## 6. Indexed configuration

### 6.1 `0xA9` — Read parameter

```text
TX: A9 04 [parameter_id: u32 BE] [checksum]
RX: A9 04 [parameter_value: u32 BE] [checksum]
```

The response contains the value, not the parameter ID. Serialize transactions so that the outstanding request is known.

### 6.2 `0xA8` — Write parameter

```text
TX: A8 08 [parameter_id: u32 BE] [value: u32 BE] [checksum]
RX: A8 04 00 00 00 00 AC
```

All 22 captured writes have matching subsequent `0xA9` readbacks.

### 6.3 Complete parameter map

The seven numeric ranges were supplied by the owner; values within each range are represented as integers, with unit increments assumed for implementation. Not every endpoint has been exercised on UART. Schedule values are represented in whole minutes since midnight.

| ID | Parameter | Range | Unit | Observed read values (decimal) | Full read packet |
| --- | --- | --- | --- | --- | --- |
| `0x00` | Dusk sensitivity | 15–87 | Unitless | 50, 70 | `A9 04 00 00 00 00 AD` |
| `0x01` | Opening duration | 2–99 | Seconds | 2, 18, 24 | `A9 04 00 00 00 01 AE` |
| `0x02` | Motion sensitivity inside | 0–99 | Unitless | 23, 87, 88, 99 | `A9 04 00 00 00 02 AF` |
| `0x03` | Motion sensitivity outside | 0–99 | Unitless | 24, 88, 99 | `A9 04 00 00 00 03 B0` |
| `0x04` | Rain sensitivity | 0–99 | Unitless | 50, 76 | `A9 04 00 00 00 04 B1` |
| `0x05` | Opening angle | 2–99 | Percent | 48, 50, 68 | `A9 04 00 00 00 05 B2` |
| `0x06` | Entry start | 0–1439* | Minutes since midnight | 0, 325, 375, 555, 885 | `A9 04 00 00 00 06 B3` |
| `0x07` | Entry end | 0–1439* | Minutes since midnight | 0, 660, 935, 1090, 1180 | `A9 04 00 00 00 07 B4` |
| `0x08` | Exit start | 0–1439* | Minutes since midnight | 0, 65, 291, 325, 440, 960 | `A9 04 00 00 00 08 B5` |
| `0x09` | Exit end | 0–1439* | Minutes since midnight | 0, 590, 1010, 1120 | `A9 04 00 00 00 09 B6` |
| `0x0A` | Sound level | 0–4 | Discrete level | 1, 3 | `A9 04 00 00 00 0A B7` |

\* 0–1439 is the ordinary encoding of times during a day; the device's exact range and special zero/start=end semantics are not independently verified.

Opening angle is a **percentage, not degrees**. The mapping to mechanical angle is unknown. Historical capture names containing "degrees" remain unchanged. Dusk and rain sensitivity are global settings; inside and outside motion sensitivity are independent. Parameter persistence across a full power cycle has not been proven.

### 6.4 Verified configuration write examples

The following table contains all 22 captured `0xA8` requests, their actual readback value and source capture. Times are seconds relative to capture start.

| Capture | Write time (s) | ID | Confirmed value | Full write packet | Readback time (s) |
| --- | --- | --- | --- | --- | --- |
| `13_opening_degrees_48` | 0.944 | `0x05` | 48 | `A8 08 00 00 00 05 00 00 00 30 E5` | 0.970 |
| `13_opening_degrees_68` | 1.659 | `0x05` | 68 | `A8 08 00 00 00 05 00 00 00 44 F9` | 1.686 |
| `14_opening_duration_18_seconds` | 1.100 | `0x01` | 18 | `A8 08 00 00 00 01 00 00 00 12 C3` | 1.126 |
| `14_opening_duration_2_seconds` | 1.272 | `0x01` | 2 | `A8 08 00 00 00 01 00 00 00 02 B3` | 1.299 |
| `15_sound_level_1` | 0.899 | `0x0A` | 1 | `A8 08 00 00 00 0A 00 00 00 01 BB` | 0.946 |
| `15_sound_level_3` | 0.740 | `0x0A` | 3 | `A8 08 00 00 00 0A 00 00 00 03 BD` | 0.778 |
| `18_dusk_sensor_sensitivity_down` | 1.391 | `0x00` | 50 | `A8 08 00 00 00 00 00 00 00 32 E2` | 1.436 |
| `18_dusk_sensor_sensitivity_up` | 2.678 | `0x00` | 70 | `A8 08 00 00 00 00 00 00 00 46 F6` | 2.704 |
| `19_rain_sensor_sensitivity_down` | 0.956 | `0x04` | 50 | `A8 08 00 00 00 04 00 00 00 32 E6` | 0.982 |
| `19_rain_sensor_sensitivity_up` | 0.980 | `0x04` | 76 | `A8 08 00 00 00 04 00 00 00 4C 00` | 1.031 |
| `20_motion_outside_low` | 2.205 | `0x03` | 24 | `A8 08 00 00 00 03 00 00 00 18 CB` | 2.240 |
| `21_motion_inside_high` | 1.050 | `0x02` | 87 | `A8 08 00 00 00 02 00 00 00 57 09` | 1.094 |
| `21_motion_inside_low` | 1.277 | `0x02` | 23 | `A8 08 00 00 00 02 00 00 00 17 C9` | 1.325 |
| `22_time_enter_end_11-00` | 2.628 | `0x07` | 0660 (11:00) | `A8 08 00 00 00 07 00 00 02 94 4D` | 2.654 |
| `22_time_enter_end_19-40` | 3.308 | `0x07` | 1180 (19:40) | `A8 08 00 00 00 07 00 00 04 9C 57` | 3.334 |
| `22_time_enter_start_09-15` | 2.425 | `0x06` | 0555 (09:15) | `A8 08 00 00 00 06 00 00 02 2B E3` | 2.450 |
| `22_time_enter_start_14-45` | 2.642 | `0x06` | 0885 (14:45) | `A8 08 00 00 00 06 00 00 03 75 2E` | 2.668 |
| `22_time_leave_end_09-50` | 2.743 | `0x09` | 0590 (09:50) | `A8 08 00 00 00 09 00 00 02 4E 09` | 2.768 |
| `22_time_leave_end_16-50` | 2.244 | `0x09` | 1010 (16:50) | `A8 08 00 00 00 09 00 00 03 F2 AE` | 2.291 |
| `22_time_leave_start_01-05` | 2.804 | `0x08` | 0065 (01:05) | `A8 08 00 00 00 08 00 00 00 41 F9` | 2.830 |
| `22_time_leave_start_07-20` | 2.777 | `0x08` | 0440 (07:20) | `A8 08 00 00 00 08 00 00 01 B8 71` | 2.817 |
| `22_time_leave_start_16-00` | 3.451 | `0x08` | 0960 (16:00) | `A8 08 00 00 00 08 00 00 03 C0 7B` | 3.477 |

## 7. Clock and schedule handling

### 7.1 Timer arithmetic

For parameters `0x06`–`0x09`:

```text
value = hour * 60 + minute
hour = value // 60
minute = value % 60
```

Example: exit start 07:20 is 440 decimal (`0x000001B8`), so the write frame is `A8 08 00 00 00 08 00 00 01 B8 71`. Enable the timer separately using feature bit `0x00000008`. All nine captured schedule writes match their recorded time and readback. Behavior at midnight, start=end, overnight intervals and clock shifts is unverified.

### 7.2 `0x24` — Clock synchronization (provisional)

Request: `24 04 [time: u32 BE] [checksum]`. All 11 valid requests returned the zero-payload reply `24 00 24`.

Two distinct formats occur in captures. Smaller values correspond to seconds since midnight; larger values represent plausible Unix-like timestamp values. The unit/epoch choice and timezone semantics for the larger format are not established.

| Capture | Time (s) | Complete request | Decimal value | Candidate interpretation |
| --- | --- | --- | --- | --- |
| `01_idle` | 28.444 | `24 04 6B 31 48 20 2C` | 1798391840 | 2026-12-27 17:17:20+00:00 (if UTC epoch) |
| `02_app_open` | 0.323 | `24 04 6B 31 48 55 61` | 1798391893 | 2026-12-27 17:18:13+00:00 (if UTC epoch) |
| `12_set_timezone` | 0.938 | `24 04 00 00 F8 F4 14` | 63732 | 17:42:12 (seconds since midnight) |
| `19_rain_sensor_on` | 2.106 | `24 04 6B 31 50 1D 31` | 1798393885 | 2026-12-27 17:51:25+00:00 (if UTC epoch) |
| `23_motion_entry` | 10.440 | `24 04 6B 31 59 53 70` | 1798396243 | 2026-12-27 18:30:43+00:00 (if UTC epoch) |
| `24_clock_sync` | 0.913 | `24 04 00 01 04 85 B2` | 66693 | 18:31:33 (seconds since midnight) |
| `24_clock_sync` | 4.705 | `24 04 00 01 04 88 B5` | 66696 | 18:31:36 (seconds since midnight) |
| `24_clock_sync` | 8.247 | `24 04 00 01 04 8C B9` | 66700 | 18:31:40 (seconds since midnight) |
| `25_boot` | 63.136 | `24 04 6B 31 5A 68 86` | 1798396520 | 2026-12-27 18:35:20+00:00 (if UTC epoch) |
| `25_boot` | 63.817 | `24 04 6B 31 5A 69 87` | 1798396521 | 2026-12-27 18:35:21+00:00 (if UTC epoch) |
| `rfid_pet2_entry` | 15.393 | `24 04 6B 31 5D C5 E6` | 1798397381 | 2026-12-27 18:49:41+00:00 (if UTC epoch) |

The short-form clock-sync recording progresses from 18:31:33 to 18:31:40, matching elapsed capture time. The larger values are consistent with capture archive timestamps when interpreted as an epoch, but these archive timestamps do not independently establish UTC versus local-clock-as-epoch encoding. The difference is not explained by operating mode alone: both types were observed while the door was off. Whether the two forms represent manual versus automatic synchronization is provisional. No confirmed clock readback or timezone-setting command exists. Do not automatically write either form before verifying the displayed clock.

### 7.3 12/24-hour display mode

Feature bit `0x80` selects 12-hour when set, 24-hour when clear. The app uses the following sequence in its recordings:

1. Read `0x6E` with selector `0x80`.
2. Set `0x80` using `6F 04 00 00 00 80 F3`, or clear it using `70 04 00 00 00 80 F4`.
3. Send `51 04 00 00 00 0C 61` twice, about 215–230 ms apart.
4. Read `0x6E` / `0x6D` to verify the flag.

In the 12-hour capture the first sequence did not change the readback; the second did. The purpose and necessity of the button-emulation argument `0x0C` remain unknown. Treat clock-format and synchronization writes as experimental, not required startup actions.

## 8. RFID and opening-event handling

### 8.1 `0x74` — Opening event code

Request: `74 00 74`. Reply: u32 event code. The original module queries this command after observing a door opening. The complete event-query evidence follows.

| Capture | Query time (s) | Full response | Decimal code | 0x56 slot |
| --- | --- | --- | --- | --- |
| `04_remote_open` | 5.346 | `74 04 00 00 00 00 78` | 0 | Not queried |
| `22_rfid_exit` | 3.864 | `74 04 00 00 00 65 DD` | 101 | 0 |
| `23_motion_entry` | 7.648 | `74 04 00 00 03 E8 63` | 1000 | Not queried |
| `23_motion_exit` | 7.956 | `74 04 00 00 03 E8 63` | 1000 | Not queried |
| `23_rfid_entry` | 3.320 | `74 04 00 00 00 65 DD` | 101 | 0 |
| `23_rfid_second_pet` | 5.607 | `74 04 00 00 00 02 7A` | 2 | 1 |
| `rfid_pet2_exit` | 9.922 | `74 04 00 00 00 66 DE` | 102 | 1 |

### 8.2 `0x56` — Recognized RFID slot

Request: `56 00 56`. Reply: u32 slot index.

| Index | Observed reply |
|---:|---|
| 0 | `56 04 00 00 00 00 5A` |
| 1 | `56 04 00 00 00 01 5B` |

The owner confirmed that pets are registered in numbered slots. `0x56` returns the zero-based slot of the recognized RFID event in the captures; it is not the transponder UID.

### 8.3 Event interpretation

| Event | Decimal `0x74` value | Slot / direction |
|---|---|---|
| Remote-triggered opening | 0 | Direction unknown |
| Motion-triggered opening | 1000 | Direction unknown |
| RFID entry | slot + 1 | Outside → inside opening side |
| RFID exit | slot + 101 | Inside → outside opening side |

The 100-point offset is decimal. The rule is **user-confirmed for implementation**: slot 0 corresponds to codes 1 / 101, slot 1 to 2 / 102. Both 2 and 102 were observed for slot 1. Higher slots follow the user-confirmed formula but were not independently tested. Independently query `0x56` and validate that the slot matches the event code before assigning direction. Unknown or inconsistent codes should be exposed as unknown.

Evidence limitation: `23_rfid_entry` returned code 101 for slot 0, an exit under this interpretation; the new `rfid_pet2_entry` capture contained no position change or event query. These raw observations are not silently discarded. The rule is accepted based on the owner's explicit confirmation, not because every directional capture independently demonstrated it. Both motion directions returned 1000.

The original app labels events as pets entering or leaving, but there is no independent confirmation of physical passage. Do not use these events as authoritative presence or indoor/outdoor location sensors. A read may return stale event data; read-clear versus persistent behavior is unknown.

### 8.4 `0x58` — Candidate registered-slot indicator

Request: `encode(0x58, u32(index))`. Indices 0–19 were queried. All valid replies contain u32 0 or 1.

| Index | Observation |
|---|---|
| 0 | 1 in all 18 complete index-0 reads |
| 1 | 0 in 16 reads; 1 in two reads after second-pet registration |
| 2–19 | 0 in all complete reads |

The two positive index-1 reads occurred in `rfid_pet2_entry` and `rfid_outside_inside_off`. This suggests a registered or activated slot flag. It does not demonstrate physical pet presence, nor establish the maximum supported slot count. Separate registration/deactivation captures are needed to distinguish these possibilities.

Representative full frames:

```text
TX 58 04 00 00 00 00 5C
RX 58 04 00 00 00 01 5D

TX 58 04 00 00 00 01 5D
RX 58 04 00 00 00 00 5C  (earlier)
RX 58 04 00 00 00 01 5D  (after second-pet registration)
```

### 8.5 `0x72` — Unknown indexed query

Payload: u32 index, observed 0–19. All 218 valid replies are `72 04 00 00 00 00 76`. Example request for slot 0: `72 04 00 00 00 00 76`; for slot 1: `72 04 00 00 00 01 77`. Normal polling sometimes selects indices corresponding to registered pets, but the original module also scans all 20 indices. Its role remains unknown.

## 9. Startup and version identification

### 9.1 `0x00` and `0x01`

Version information is returned as NUL-terminated ASCII.

| ID | Request | Observed string (excluding NUL) | Payload length |
|---|---|---|---:|
| `0x00` | `00 00 00` | `petwalk BL V5.3 r1223` | 22 |
| `0x01` | `01 00 01` | `evcore_m3-V1.4.1` | 17 |

Full replies:

```text
00 16 70 65 74 77 61 6C 6B 20 42 4C 20 56 35 2E 33 20 72 31 32 32 33 00 22
01 11 65 76 63 6F 72 65 5F 6D 33 2D 56 31 2E 34 2E 31 00 0A
```

### 9.2 Observed restart sequence

Capture `25_boot` (which unit restarted is not confirmed):

| Time from capture start | Observation |
|---|---|
| 0–7.788 s | Normal polling; mode off |
| 7.935 s | Isolated byte 0x00 with UART stop-bit error; traffic gap |
| 18.852, 27.981 s | Version query 0x00 |
| 37.990 s | Firmware version query 0x01 |
| 38.010 s | Unknown 0xAA; reply 1 |
| 38.023, 38.044 s | Repeated 0x00 |
| ~60.9 s | Indexed 0x58 polling resumes |
| 61.320–61.376 s | 0x71 reports off, 0x44 reports closed, 0x6D reports mask 2 |
| 63.136, 63.817 s | 0x24 clock synchronization, epoch-like values |

Also observed: 0x2F, 0x7C, 0x26, 0x8B and 0x8C. The seven configuration parameters read both before and after the restart remained unchanged, as did operating mode, feature mask and closed door position. Since the scope of the restart is not confirmed, this does not prove nonvolatile persistence.

There is no demonstrated mandatory handshake. Neither the observed intervals nor the unknown startup commands should be treated as required initialization. A replacement should initially test known read queries with timeout/backoff rather than replicate the entire captured sequence.

## 10. Unresolved commands

All listed frames are valid captured packets, not newly inferred operations. A no-payload request is not sufficient proof that a command is read-only. Unknown commands may have side effects and should not be replayed blindly.

| ID | Full request | Full reply | Valid pairs |
| --- | --- | --- | --- |
| `0x26` | `26 00 26` | `26 04 00 00 00 00 2A` | 5 |
| `0x2F` | `2F 00 2F` | `2F 04 00 00 00 01 34` | 6 |
| `0x7C` | `7C 04 00 00 00 02 82` | `7C 04 00 00 00 00 80` | 16 |
| `0x7C` | `7C 04 00 00 00 04 84` | `7C 04 00 00 00 00 80` | 4 |
| `0x8B` | `8B 00 8B` | `8B 04 00 00 00 00 8F` | 4 |
| `0x8C` | `8C 04 00 00 00 03 93` | `8C 04 00 00 00 00 90` | 4 |
| `0xAA` | `AA 00 AA` | `AA 04 00 00 00 01 AF` | 1 |
| `0xB9` | `B9 00 B9` | `B9 01 00 BA` | 190 |

`0xB9` is unusual in returning a single zero byte rather than u32 zero. `0x7C` was seen with arguments 2 and 4; `0x8C` with argument 3. Other unresolved selectors/arguments belong to the partially decoded commands in sections 5–8. RFID registration/deletion, actual transponder UID, detailed per-pet policy, live sensor measurements, physical position/angle, fault/obstruction report commands and general error codes have not been decoded.

The LED brightness control in the original app adjusts the LED on the control module itself; the three captured brightness changes have no door configuration writes. It is intentionally excluded from the door command map.

## 11. Client implementation guidance

A local client (ESPHome, microcontroller firmware or a serial test harness) should:

1. Use a single outstanding request; validate matching ID, length and checksum. Enforce a timeout, quiet backoff, and discard late or unsolicited data. Do not assume every possible payload length is understood.
2. Start query-only with `0x44`, `0x71`, `0x6D` and `0xA9`; known version queries are optional. Query-only mode still transmits UART requests; it is not a passive sniffer.
3. Keep caches with timestamps and explicitly identify stale/offline states. Avoid optimistic UI states, particularly for motor position and settings.
4. Validate writes against the user-confirmed bounds. Read current state before changing it, send only the intended bit or parameter, check the acknowledgment and verify with the corresponding read query. Do not assume a zero acknowledgment proves a setting or movement completed.
5. For movement or operating-mode toggles, check fresh state immediately before sending. Never automatically retry a toggle, and do not issue motion from an unknown/intermediate state. The original door controller remains authoritative; there is a race between state read and toggle.
6. For opening events, initially query `0x74` once per observed closed→open/intermediate cycle, followed by `0x56` for candidate RFID codes. Keep raw codes, slot and direction, and record observation time; polling may miss short cycles and the controller does not return a verified event timestamp.
7. Do not restore or automatically write prior state on boot. Enable configuration writes and movement separately after supervised hardware tests. Keep unknown commands, the provisional slot scan and clock changes disabled until their behavior is verified.

Prototype timing choices such as a 180 ms response timeout or 1 s position polling may be reasonable starting points based on the measurements, but are not protocol requirements. Verify on the installed hardware rather than treating a simulation as validation of physical behavior.

## 12. Evidence, coverage and reproduction

### 12.1 Dataset summary

| Metric | Value |
|---|---:|
| Original recordings | 73 |
| Decoded transaction records | 4,324 |
| Complete valid request/reply pairs | 4,320 |
| Frames in complete pairs | 8,640 |
| Additional complete requests with truncated responses | 3 |
| Complete checksum-valid frames | 8,643 |
| Isolated invalid UART byte | 1 |
| Distinct valid command IDs | 23 |

No complete frame in the validated pairs failed the checksum rule. The three truncated responses are at the ends of `18_dusk_sensor_on`, `21_motion_inside_low`, and `rfid_inside_outside_on`. An isolated UART stop-bit error was recorded during `25_boot`. Incomplete/invalid records are preserved in the transaction CSV, excluded from valid pair counts, and must not be interpreted as valid responses.

### 12.2 Reproduce the analysis

- `analysis/decode_petwalk.py`: NumPy-based decoder for extensionless PulseView/sigrok ZIP recordings.
- `analysis/transactions.csv`: timestamped captured request/response frames and validation status.

From an extracted copy of the respository:

```bash
cd analysis
python3 -m pip install numpy
python3 decode_petwalk.py --output transactions.csv /path/to/captures/*
```

The supplied recordings use 2 MHz or 12 MHz sampling, D0 module TX and D2 door TX. Use the decoder's `--help` for configurable options. Treat raw capture data as private unless the owner explicitly chooses to publish it.

### 12.3 Open investigations

- Verify electrical compatibility and power-supply budget, connector family and protection requirements.
- Determine clock synchronization format and timezone semantics; verify timing at schedule boundaries.
- Confirm 0x58 registration indicator and 0x72 per-index meaning through controlled settings captures.
- Test event data lifetime, additional RFID slots, direction readback and repeat event behavior.
- Identify error/status reporting and any necessary startup sequence without probing unknown write operations.
- Compile and validate the replacement firmware on the actual ESP32 variant and test on the door. The previously generated ESPHome prototype has host-side simulation tests only; it is not hardware-validated.

**End of specification.**
