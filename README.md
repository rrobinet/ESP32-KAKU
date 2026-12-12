# ESP-NOW – KAKU Emulation

A modern ESP-NOW replacement for 433 MHz KAKU / Chacon (DiO) home automation power switching, built on ESP32 Supermini boards.

It keeps the simplicity of a KAKU installation (handheld remote → plug-in power switch) and adds **bidirectional feedback**, a **web interface with scheduler**, **MQTT** and **anti-replay protection**.

> ⚠️ **Mains voltage.** The power switch and web controller are wired to 230 V AC. Build and wire them only if you are qualified to do so and follow your local regulations.

## Why ESP-NOW?

KAKU (Klik-Aan Klik-Uit) is simple, cheap and has excellent indoor range, but it is one-way (no feedback) and its codes can be replayed. Wi-Fi solves that but is heavy: connecting to a router takes seconds and a lot of energy. **ESP-NOW** sits in between: it uses the ESP32's 2.4 GHz radio at OSI layer 2 only (MAC addressing, no IP, no handshake), so a command goes out in a few milliseconds, and devices can talk both ways without a router.

| | KAKU 433 MHz | Wi-Fi | ESP-NOW |
| --- | --- | --- | --- |
| Direction | One-way | Two-way | Two-way |
| Setup | Plug & play | Router, association | Simple, no router |
| Latency | Very low | Seconds at connection | A few ms |
| Power | Very low | High | Low |
| Indoor range | Excellent | Moderate | Moderate |
| IP / MQTT | No | Yes | No (bridged by the web controller) |

## System

| Mote | MCU | Role | Power |
| --- | --- | --- | --- |
| Handheld Controller (Master) | ESP32-S3 Supermini | ON/OFF/Group commands, fire-and-forget | LiPo, deep sleep |
| Power Switch (Slave) | ESP32-C3 Supermini | Drives a relay, broadcasts its status | Mains (AC-DC 5 V) |
| Web Controller (Master) | ESP32-S3 Supermini | Web UI, scheduler, NTP, MQTT bridge | Mains (AC-DC 5 V) |

## How it works

**Broadcast and IDs.** Every message is an ESP-NOW broadcast (`FF:FF:FF:FF:FF:FF`). Slaves therefore cannot filter on the sender's MAC: they read an ID inside the payload instead. Each mote's ID is a 12-character string derived from its MAC address (*MasterID*, *SlaveID*), so no manual assignment is needed.

**Pairing.** A slave ignores every master until it is paired. Press the slave's button to enter configuration mode, then press a unit's ON button on the master: the slave stores the MasterID, the unit number and the sequence number in non-volatile memory, and confirms with two relay clicks and two LED flashes. A slave can store up to 10 masters with up to 10 units each. Unit 0 is reserved for group commands; OFF while in configuration mode deregisters.

**Units, not devices.** A master only knows *unit numbers* (1 to 16, i.e. 4 buttons × a 4-position slide switch, plus a group). A slave can answer to several units, and several slaves can share a unit:

```
Master A, Unit 1 → Slave 1
Master A, Unit 3 → Slave 2
Master A, Unit 4 → Slave 1 AND Slave 2   (both registered Unit 4)
Master A, Group  → every slave registered in A's group
Master B, Unit 1 → Slave 3 only
```

**Command message (25 bytes):** Master ID (13) · sequence number (8) · unit (1) · state (1) · group flag (1) · dim level (1, not implemented yet).

**Anti-replay.** Each command carries a 64-bit counter, hashed with the master's MAC address and stored in NVS so it survives reboots. A slave accepts a command only if its sequence is greater than the last one and within a window of 50. A replayed, corrupted or too-distant message is rejected, and the offending master is erased from that slave, which must then be re-paired. All paired slaves update their counter on every command from a registered master, even when it targets another slave. The hash is lightweight, not cryptographic: it stops casual replay, not a determined attacker, and ESP-NOW broadcast cannot be encrypted.

**Status feedback.** After every validated command the slave broadcasts a status message (29 bytes: message type, SlaveID, MasterID, unit, ON/OFF). The web controller listens to all of them, so its dashboard stays correct even when a handheld sent the command. A slave that does not answer is shown as `DEAD`. Handheld masters also broadcast a *battery low* message (threshold 3.6 V).

**Web controller.** It runs Wi-Fi in AP + STA mode alongside ESP-NOW and provides:
- unit labels, registration management and manual control
- a weekly scheduler: 4 events per day, per unit, one-minute precision, backed by a DS3231 RTC and resynchronised by NTP every 6 hours
- a status dashboard for slaves and handheld batteries
- an MQTT bridge that publishes every status message to your home-automation broker

## Documentation

| Document | Content |
| --- | --- |
| **ESP-NOW KAKU – Principles** | Protocol comparison, architecture, pairing, message formats |
| **ESP-NOW KAKU – Design** | Schematics, PCB, BOM, enclosures, assembly, firmware notes |
| **ESP-NOW KAKU – User Manual** | Configuration, web UI, MQTT, LED status, troubleshooting |

## Repository content

| Item | Description |
| --- | --- |
| `ESP-S3_KAKU_MASTER_Vx.y` | Handheld Master firmware |
| `ESP-S3_KAKU_WEB_MASTER_Vx.y` | Web Controller firmware |
| `ESP-C3_KAKU_SLAVE_Vx.y` | Power Switch firmware |
| `ESP_KAKU_MASTER_TOP.stl`, `ESP_KAKU_MASTER_BOTTOM.stl` | Handheld enclosure (3D print) |
| `ESP_KAKU_PCBS.ZIP` | Gerber files, 3 boards panelised in 10 × 10 cm (JLCPCB) |

KiCad sources are not published (non-standard footprints); Gerbers only.

## Quick start

1. Build the boards from the Gerbers and the Design document (an SMD hot plate is needed for the ESP32-S3 module).
2. Install **Arduino IDE 1.8.19** with **ESP32 Board Manager 3.3.0**.
3. Flash each firmware (`ESP32-S3 Dev Module` for masters, `ESP32-C3 Dev Module` for the slave).
4. Pair each slave with a master (see the User Manual).

Supermini tips: set *Tools › USB CDC On Boot: Enabled* before compiling; on the S3, hold **BOOT** while powering to upload. Disable `#define DEBUG` for production. Flashing a new firmware version resets the NVS, so slaves must be paired again.

## Known limitations

- **Wi-Fi channel:** ESP-NOW and the web controller's Wi-Fi share one channel. Use a router or access point with a **fixed channel**, or ESP-NOW is lost when the router changes channel.
- **Range:** 2.4 GHz has less range and wall penetration than 433 MHz.
- **Battery life:** about 700 µA in deep sleep on the handheld, so expect weeks to months between charges, not years.
- **Security:** no encryption in broadcast mode; only the anti-replay mechanism applies.

**Verdict:** best suited to fixed, mains-powered installations where the web UI and MQTT add value. For long-life battery remotes, an ATmega328 + RFM69 design remains more practical.

## License

For educational and personal use. See the `LICENSE` file in each firmware package. Gerbers, STL and firmware are provided as-is, without warranty.

