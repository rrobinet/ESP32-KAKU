# ESP-NOW – KAKU Emulation

An emulation of 433 MHz KAKU / Chacon (DiO) remote-controlled power plugs, using ESP32 boards and the ESP-NOW protocol.

This is a **challenge and evaluation project**: it explores how far ESP-NOW can emulate a KAKU system and what it brings or costs in practice. It is not a ready-made solution for hobbyists.

> ⚠️ **Mains voltage.** The power switch and the web controller are wired to 230 V AC. Build and wire them only if you are qualified to do so and follow your local regulations.

## 1. What is KAKU?

KAKU (*Klik-Aan Klik-Uit*, "click on, click off") is a popular low-cost system to switch lamps and appliances by remote control, common in the Benelux and sold under the Chacon and DiO brands. It has two parts:

- a **handheld remote** with ON/OFF buttons for 4 units (16 with its slide switch) and a group button;
- **plug-in receivers** that you pair with the remote by pressing a button on the receiver, then a button on the remote.

It works at 433 MHz and needs no router, no server and no programming. It is cheap, simple, and the radio goes through walls well.

Its limits: communication is **one-way** (the remote never knows if the plug obeyed), the codes can be **recorded and replayed**, there is **no scheduling** beyond basic timers, and **no link to home automation** systems.

## 2. The ESP32 approach

This project keeps the KAKU way of working (remote → plug, units, groups, pairing by button) but replaces the 433 MHz radio with **ESP-NOW**, a protocol from Espressif that sends short messages directly between ESP32 boards over the 2.4 GHz radio: no router, no connection set-up, a few milliseconds per message, and both directions.

What this adds compared to KAKU:

- **status feedback**: each plug confirms its state after every command
- **anti-replay protection**: a recorded command cannot be reused
- **web controller** with a weekly scheduler, a live status dashboard and an **MQTT** link to home automation
- **rechargeable handheld** that warns when its battery is low

What you give up: shorter range and wall penetration (2.4 GHz instead of 433 MHz), and a battery life of weeks to months instead of years.

## 3. Architecture in short

| Mote | Board | Role |
| --- | --- | --- |
| **Handheld Controller** (Master) | ESP32-S3 | Battery-powered remote: sends ON/OFF commands for 16 units and a group |
| **Power Switch** (Slave) | ESP32-C3 | Mains-powered plug with a relay: executes commands, then reports its state |
| **Web Controller** (Master) | ESP32-S3 | Mains-powered hub: web page, scheduler, status dashboard, MQTT bridge |

```
 Handheld Controller ──ESP-NOW──►  Power Switch(es)  ──status──►  Web Controller ──Wi-Fi──► browser / MQTT
 Web Controller      ──ESP-NOW──►  Power Switch(es)
```

Commands are broadcast, and each plug only obeys the remotes it has been paired with. The details are in the documents below.

## 4. Documentation

All documents are in the [`docs/`](docs/) folder.

| Read this | If you want to know |
| --- | --- |
| [**Principles**](docs/ESP-NOW%20-%20KAKU%20Emulation%20-%20Principles%20v1.1.pdf) | how KAKU, Wi-Fi and ESP-NOW compare, how pairing, units, groups, anti-replay and status messages work |
| [**Design**](docs/ESP-NOW%20-%20KAKU%20Emulation%20-%20Design%20v1.3.pdf) | how to build it: schematics, PCBs, parts list, enclosures, firmware notes |
| [**User Manual**](docs/ESP-NOW%20-%20KAKU%20Emulation%20-%20User%20Manual%20v1.1.pdf) | how to use it: pairing, web interface, scheduling, MQTT, LED signals |

## 5. Project content

- **Firmware**: one Arduino (C++) sketch per mote, built with Arduino IDE 1.8.19 and ESP32 Board Manager 3.3.0. The handheld sleeps between button presses to save its battery.
- **Web interface**: served by the Web Controller, it shows system information, lets you set Wi-Fi, time zone and MQTT, name and register units, program the weekly schedule (4 events per day, up to 16 units), switch units manually and monitor the plugs and the handheld batteries.
- **PCBs**: one board per mote (handheld, power switch, web controller), designed in KiCad. Gerber files are provided, panelised in one 10 × 10 cm order. KiCad sources are not published.
- **Enclosures**: the handheld has a 3D-printed case (two STL parts). The power switch and the web controller are built into ready-made mains enclosures.

| Folder | Content |
| --- | --- |
| [`docs/`](docs/) | Principles, Design and User Manual (PDF) |
| [`firmware/`](firmware/) | Arduino sketches, one folder per mote (see below) |
| [`gerber/`](gerber/) | Gerber files for the 3 boards |
| [`enclosure/`](enclosure/) | STL files for the handheld case |

Firmware folders:

| Mote | Folder |
| --- | --- |
| Handheld Controller | [`ESP32-S3_KAKU_MASTER_V2.4`](firmware/ESP32-S3_KAKU_MASTER_V2.4) |
| Web Controller | [`ESP32_S3_KAKU_WEB_MASTER_v2.1`](firmware/ESP32_S3_KAKU_WEB_MASTER_v2.1) |
| Power Switch | [`EESP32-C3_KAKU_SLAVE_V2.5`](firmware/EESP32-C3_KAKU_SLAVE_V2.5) |

## 6. Before you start

Read the **Principles** document first to understand how the system works, then the **Design** document before building anything. Use the **User Manual** once the modules are running.

## License

For educational and personal use. See the `LICENSE` file in each firmware package. Provided as-is, without warranty.
