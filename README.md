# Rollus - 433.92 MHz RF Roller Shutter Control & Remote Emulation for ESPHome

An ESPHome component and firmware configuration for bidirectional control of proprietary 433.92 MHz RF roller shutter motors using an **ESP32** and a **CC1101** transceiver.

This project enables complete local control via Home Assistant: it emulates original remote controls, receives and decodes signals from physical remotes to keep shutter states synchronized, persists rolling code counters in non-volatile storage (NVS), and provides diagnostic programming buttons for pairing new motors.

---

## Features

- **Bidirectional RF Communication (433.92 MHz):**
  - **Transmitter:** Emulates physical remotes with exact Manchester encoding and checksum calculation to control shutters directly.
  - **Receiver & State Sync:** Listens for physical remote presses, decodes incoming telegrams, updates Home Assistant cover states in real time, and synchronizes rolling counters.
- **Universal, CRC-8 Verified Protocol Engine (`rollus_protocol.h`):**
  - Clean 6-byte plaintext protocol + standard CRC-8 (`0x07`, Final-XOR `0x0C`) with zero hardcoded remote tables or masks.
  - Supports any physical remote (16-bit serial + channel byte) and unlimited arbitrary virtual remotes.
- **Automatic Remote Sniffer & Log Assistant:**
  - Pressing an unregistered physical remote verifies its CRC-8 and prints a ready-to-copy 1-line configuration (`register_shutter`) directly into the ESPHome log.
- **Home Assistant Cover & Diagnostic Integration:**
  - Time-based cover entities with configurable open/close travel durations (`number` config entities).
  - Dedicated **Diagnostic Programming Buttons** (`entity_category: diagnostic`) to trigger the pairing command (`0xA1`, UP+DOWN) directly from Home Assistant.
- **NVS Counter Persistence:**
  - Rolling code counters for every remote are saved to ESP32 Flash (NVS) to ensure continuity across reboots and power outages.
- **Interactive Code Calculator (`rolladen_rechner.html`):**
  - Offline web tool to simulate, verify, and calculate rolling codes, checksums, and hex frames for any remote ID.

---

## Hardware Setup

| ESP32 Pin | CC1101 Pin | Function |
| :--- | :--- | :--- |
| **3.3V** | VCC | Power Supply (3.3V only) |
| **GND** | GND | Ground |
| **GPIO 18** | SCK | SPI Clock |
| **GPIO 19** | MISO / SO | SPI Master In Slave Out |
| **GPIO 23** | MOSI / SI | SPI Master Out Slave In |
| **GPIO 5** | CSN / CS | SPI Chip Select |
| **GPIO 21** | GDO0 | Transmitter Output (remote_transmitter) |
| **GPIO 22** | GDO2 | Receiver Input (remote_receiver) |

---

## Protocol Overview

- **Frequency & Modulation:** 433.92 MHz, ASK/OOK.
- **Encoding:** 64-bit Manchester encoding with `400 µs` half-bit duration (`50` preamble pairs, `5` repeats).
- **Telegram Structure (8 Bytes on Air, `raw[0..7]`):**

```text
[ R0 ] [ R1 ] [ R2 ] [ R3 ] [ R4 ] [ R5 ] [ R6 ] [ R7 ]
  │      └──────┴──────┴──────┴──────┘      │      └── Identical to R0 (CRC-8)
  │             Plaintext P[1..5] ^ CRC     └───────── Rolling code: Serial_Lo ^ c
  └─────────────────────────────────────────────────── CRC-8 (poly 0x07, init 0x00, xor 0x0C) over P[1..6]
```

- **Plaintext Payload (`P[1..6]`):**
  - `P[1]`: Protocol Header (`0x01`)
  - `P[2]`: Command (`0x80`=UP, `0x40`=STOP, `0x20`=DOWN, `0xA0`=PROG)
  - `P[3]`: Channel / Type byte (e.g. `0x31` / `0xB1` for 2-channel remotes, `0xFF` for 1-channel remotes)
  - `P[4..5]`: 16-bit Remote Serial Number (`Serial_Hi`, `Serial_Lo`)
  - `P[6]`: Rolling code carrier (`Serial_Lo ^ c`, with `c = T` for UP/PROG, `T ^ 0xC0` for STOP, `T ^ 0xA0` for DOWN)

---

## Quickstart & Configuration

### 1. Register Shutters in `rollus.yaml`

In `rollus.yaml`, add your shutters under `on_boot` using the compact 1-line registration syntax:

```yaml
# Syntax: rollus.register_shutter(shutter_id, serial_16bit, channel_byte, id(cover_entity));
on_boot:
  - priority: 600
    then:
      - lambda: |-
          rollus.set_transmitter_fn([](const std::vector<int32_t> &pulses) {
            auto call = id(rf_transmitter).transmit();
            call.get_data()->set_data(pulses);
            call.perform();
          });

          // Physical remote examples:
          rollus.register_shutter(1, 0x88E6, 0xB1, id(rolladen_3));
          rollus.register_shutter(2, 0x88E6, 0x31, id(rolladen_4));

          // Arbitrary virtual remote example:
          // rollus.register_shutter(3, 0x1001, 0x31, id(rolladen_neu));
```

### 2. Discovering a New / Unknown Remote

1. Flash the ESP32 and open the ESPHome log: `esphome logs rollus.yaml`.
2. Press any button on the physical remote control.
3. The sniffer will automatically verify the CRC-8 and output the exact configuration line:

```text
[W][Rollus]: Unbekannte FB -> Seriennr: 0x88E6 | Kanal: 0xB1 | Taste: HOCH | T: 227
[W][Rollus]: >>> In rollus.yaml unter on_boot einfuegen (X = freie Rolladen-Nr.):
[W][Rollus]:     rollus.register_shutter(X, 0x88E6, 0xB1, id(rolladen_X));
```

4. Copy the line into your `rollus.yaml`, assign a free shutter number `X`, define your `time_based` cover entity with `rollus.send(X, 0x80)` / `0x20` / `0x40`, and you are ready to go!

### 3. Diagnostic Programming Buttons (Pairing)

To pair a motor with a new virtual ID or put the motor into programming mode without touching the physical remote, add diagnostic button entities in `rollus.yaml`:

```yaml
button:
  - platform: template
    name: "Schlafzimmer klein Programmieren"
    id: btn_prog_3
    entity_category: diagnostic
    icon: "mdi:cog-sync"
    on_press:
      - lambda: rollus.send(1, 0xA0);
```

These buttons are categorized under **Diagnostic** in Home Assistant, keeping your main dashboard clean while giving you one-click motor pairing access whenever needed.

---

## Acknowledgments & Credits

Special thanks to GitHub user **[@GuentherP](https://github.com/GuentherP)** for his foundational reverse-engineering work and in-depth analysis of the 433.92 MHz RF signal structure. 

His insights and discussion in [SignalDuinoCpp Discussion #2](https://github.com/GuentherP/SignalDuinoCpp/discussions/2#discussioncomment-18776578) laid the crucial groundwork for decoding the frame layout, Manchester timing, and checksum logic.

---

## License

This project is licensed under the [Apache License 2.0](LICENSE).
