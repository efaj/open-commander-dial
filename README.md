# Open Commander Dial

[![CI](https://github.com/efaj/open-commander-dial/actions/workflows/ci.yml/badge.svg)](https://github.com/efaj/open-commander-dial/actions/workflows/ci.yml)
[![Release & Firmware Pages](https://github.com/efaj/open-commander-dial/actions/workflows/release.yml/badge.svg)](https://github.com/efaj/open-commander-dial/actions/workflows/release.yml)

An open-source, cross-architecture C++20 tabletop Commander life counter and synced pod tracker targeting round ESP32 rotary dials (`ESP32-S31`, `ESP32-S3`, `ESP32-C3`), a zero-app smartphone web companion, and a desktop SDL2 multi-dial simulator.

**1-Click USB Web Flasher (Chrome / Edge):** [efaj.github.io/open-commander-dial](https://efaj.github.io/open-commander-dial/)

## Screenshots

| Tabletop Home (`360×360`, Mana Glow) | Counters Drawer (`360×360`) | D20 Takeover (`360×360`) |
| :---: | :---: | :---: |
| ![Home Screen](docs/images/dial_home_360.png) | ![Counters Screen](docs/images/dial_counters_360.png) | ![D20 Overlay](docs/images/dial_d20_360.png) |

| Host QR Bridge (`360×360`, PIN) | Touch-Only Compact (`240×240`, Chrono Ring) |
| :---: | :---: |
| ![Host QR Screen](docs/images/dial_qr_360.png) | ![Compact 240x240 Screen](docs/images/dial_compact_240.png) |

## Key Features

- **Lock-Free Multi-Dial Sync (`<= 250 B`):** Pure C++20 per-field LWW CRDT state (`(game_epoch, seq, writer_slot)` with deterministic tie-breaking) serialized with explicit little-endian `CRC16-CCITT` frames over ESP-NOW / local UDP. Supports 2–6 seats, `6×6` primary + partner Commander Damage with input-time auto-life, Commander Tax, Poison, Energy, Experience, Radiation, Storm, Monarch, Initiative, City's Blessing, The Ring, Speed, Day/Night, and KO / turn skipping.
- **Spin-Anchored Gesture UX:** `750 ms` gesture lock prevents remote packets from rebasing active rotary spins, paired with a `4 s` delta preview badge, long-press opponent proxy editing, lethal `KO?` prompt (with *Still Alive* override), and full-screen D20 / D6 / Coin / First-Player overlays.
- **Zero-App Smartphone Companion (`< 16 KB` gzipped):** Host dial serves a single-file HTML/CSS/JS web app over HTTP + WebSocket with QR onboarding, optional 4-digit table PIN, in-RAM guest seat customization, client-side History log search/filters, and NVS owner profile / deck preset editing.
- **Zero-PSRAM & Multi-Resolution Safe:** Fixed static budgets (`CommanderEngine <= 4096 B`), adaptive LVGL 9 typography (`240px` / `360px` / `480px+`), outer-annulus `atan2` touch scrubbing when no rotary encoder is present, `0°/90°/180°/270°` rotation support, solo NVS match checkpoints, and built-in `DIAG` hardware bring-up view.
- **Self-Service Updates:** Bootloader rollback protection, ISA-guarded Wi-Fi HTTPS OTA (via static `ota/manifest.json` + SHA-256 verification), and GitHub Pages `tasmota-esp-web-tools@12.3.1` USB flashing.

## Hardware Target Matrix

| Board Profile | MCU / ISA | Display & Resolution | Memory | Input & Peripherals |
| :--- | :--- | :--- | :--- | :--- |
| `host_sim` | `x86_64` / `arm64` | SDL2 circular (`240` / `360` / `480`) | Desktop (static checks enforced) | Mouse touch + scroll wheel + UDP + WS |
| `jc3636f118_s31` | `ESP32-S31NRV16` (RISC-V @ 320 MHz) | `ST77916` `360×360` QSPI | 16 MB Flash, 16 MB PSRAM | `CST816S` touch, directional pulse rotary, `DRV2605L`, battery ADC |
| `waveshare_18_s3` | `ESP32-S3R8` (Xtensa @ 240 MHz) | `ST77916` `360×360` QSPI | 16 MB Flash, 8 MB PSRAM | `CST816` touch, directional pulse rotary, `DRV2605`, battery ADC |
| `m5dial_s3` | `ESP32-S3FN8` (Xtensa @ 240 MHz) | `GC9A01` `240×240` SPI | 8 MB Flash, **0 MB PSRAM** | `FT3267` touch, quadrature rotary, bezel button, piezo buzzer |
| `touch_puck_c3` | `ESP32-C3` (RISC-V) | `GC9A01` `240×240` SPI | 4 MB Flash, **0 MB PSRAM** | `CST816D` touch-only (`--no-encoder` annulus scrub fallback) |

> **USB-C Tip (`JC3636F118C` / Dual-MCU Boards):** If no serial port appears in Chrome/Edge WebSerial, flip the USB-C plug 180° (one orientation routes to USB-Serial/JTAG; the reverse routes to the companion USB path).

## Quick Start

### Desktop Simulator & Test Suite

```bash
cmake -B build_host -G Ninja -DBUILD_TESTING=ON -DBUILD_HOST_SIM=ON
cmake --build build_host
ctest --test-dir build_host --output-on-failure

# Launch a 4-dial pod on localhost (Seat 0 = Host + Web UI on :8080)
./build_host/host/sim_sdl2/open_commander_sim --seat 0 --res 360 --host --port 8080 &
./build_host/host/sim_sdl2/open_commander_sim --seat 1 --res 360 &
./build_host/host/sim_sdl2/open_commander_sim --seat 2 --res 240 &
./build_host/host/sim_sdl2/open_commander_sim --seat 3 --res 240 --no-encoder &
```

### Firmware Cross-Compilation (ESP-IDF v6.1+)

```bash
# Guition JC3636F118C (ESP32-S31, RISC-V)
idf.py -B build_s31 -DBOARD_PROFILE=jc3636f118_s31 --preview set-target esp32s31
idf.py -B build_s31 -DBOARD_PROFILE=jc3636f118_s31 build

# Waveshare 1.8" / Guition JC3636K518C (ESP32-S3, Xtensa)
idf.py -B build_s3_ws -DBOARD_PROFILE=waveshare_18_s3 set-target esp32s3
idf.py -B build_s3_ws -DBOARD_PROFILE=waveshare_18_s3 build

# M5Stack Dial (ESP32-S3, 0 MB PSRAM, 240x240)
idf.py -B build_s3_m5 -DBOARD_PROFILE=m5dial_s3 set-target esp32s3
idf.py -B build_s3_m5 -DBOARD_PROFILE=m5dial_s3 build
```

## Architecture & Layout

- `components/core_commander` — Pure ISO C++20 zero-heap CRDT state machine, event log, NVS configs, and SemVer/OTA helpers.
- `components/wire_protocol` — Endian-safe `ByteWriter`/`ByteReader` packet codecs (`<= 250 B` + `CRC16-CCITT`).
- `components/hal_interface` — Board capabilities, pulse rotary glitch filter, battery monitor, and transport contracts.
- `components/ui_lvgl` — Resolution- & rotation-adaptive LVGL 9 radial UI and procedural glyphs/overlays.
- `components/web_client` — Embedded gzipped mobile SPA and fixed-buffer JSON bridge.
- `components/esp_common_net` — Single-radio ESP-NOW scanner, SoftAP/STA HTTP+WS server, and HTTPS OTA updater.
- `boards/` & `host/sim_sdl2/` — Per-board ESP-IDF HALs and native SDL2 desktop simulator.

See [AGENTS.md](AGENTS.md) for the non-negotiable architectural invariants and pinouts.
