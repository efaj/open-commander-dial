# Open Cross-Architecture Commander Dial (`open-commander-dial`) — AGENTS.md

This file defines the non-negotiable architectural laws, hardware reference pinouts, CRDT/UX/protocol invariants, and build commands for `open-commander-dial`.

---

## 1. Non-Negotiable Architectural Laws

1. **Strict Header & Layer Quarantine:**
   - `components/core_commander`, `components/wire_protocol`, `components/hal_interface`, and `components/web_client` (JSON bridge) MUST compile as pure ISO C++20 with `-fno-exceptions -fno-rtti -Wall -Wextra -Werror`.
   - **FORBIDDEN** in `core_commander`, `wire_protocol`, `hal_interface`, and `web_client`:
     - `#include "esp_*"`
     - `#include "freertos/*"`
     - `#include "lvgl.h"`
     - Post-boot dynamic heap allocation (`new`, `malloc`, `calloc`, `realloc`, resizing `std::vector`, `std::string`, `std::map`).
   - All state must fit in deterministic fixed-capacity static structures (`static_assert(sizeof(core::CommanderEngine) <= 4096)`) so 0-PSRAM boards (`512 KB` SRAM) never fragment or OOM.

2. **ISA-Neutral Wire Serialization & 250-Byte Frame Cap:**
   - **NEVER** `memcpy` or `reinterpret_cast` raw C++ structs onto the wire. Compiler padding, alignment traps, and enum sizes vary across RISC-V, Xtensa, x86_64, and ARM64.
   - Always use explicit little-endian `wire::ByteWriter` / `wire::ByteReader` cursor helpers with `<cstdint>` fixed-width types and a trailing `CRC16-CCITT` (`poly 0x1021`, `init 0xFFFF`).
   - **HARD MTU = 250 BYTES (`kMaxWirePacketSize = 250`):** Every sync, beacon, and hello packet must fit inside 250 bytes (`ESP_NOW_MAX_DATA_LEN` for ESP-NOW v1.0 compatibility). Verified via `static_assert`.

3. **Spin-Anchored Per-Field LWW CRDT Sync (Target-Value Idempotency):**
   - Support 2–6 seats (default 4-player Commander, 40 starting life).
   - Track: Life total, `6x6` Commander Damage matrix (Primary + Partner slots, toggleable auto-life subtraction), Commander Tax (`+2` steps for Primary & Partner), Poison, Energy, Rad, Experience, Monarch/Initiative flags, active turn/clock, and a local 4-second uncommitted delta preview badge.
   - **No Additive Delta Merges:** Concurrent edits to the same seat converge to target values via `(game_epoch, seq, writer_slot)` LWW stamps (packed `uint16_t`: `bits 15..3` = 13-bit Lamport `seq`, `bits 2..0` = 3-bit `writer_slot`). Exact ties on `(game_epoch, seq, writer_slot)` with differing values resolve via deterministic join-semilattice `std::min` so split-brain divergence is impossible.
   - **Spin-Anchored Target Calculation (`750 ms` Lock vs. `4000 ms` Preview):**
     - Local spin/tap locks `gesture_anchor = field.value` when a gesture starts (`< 750 ms` since last local input on that field), emitting `target_value = gesture_anchor + local_spin_delta` (throttled `25-40 ms`).
     - Underlying LWW registers still accept higher-`(epoch, seq, writer)` remote updates monotonically, while active `gesture_anchor` does not rebase until local input pauses `> 750 ms`.
     - Input-Time-Only Commander Auto-Life: Mutate both `cmd_dmg[target][source]` AND `life[target]` registers locally at input time; NEVER subtract deltas on packet receipt.
   - **`game_epoch` Lifecycle:** Fresh boot starts at `game_epoch = 0, seq = 0` and adopts any active pod `game_epoch >= 1` snapshot without clobbering. First local edit or Host init promotes `0 -> 1`. "New Game / Reset" increments `game_epoch + 1` (skipping `0` on wrap) and zeroes field `seq`s.
   - **Event-Only Turn Clock + Observational `live_turn_elapsed_sec`:** Bump `turn_stamp` ONLY on `Pass Turn`, `Pause/Resume`, and `Pick Random 1st Player` (`picker_nonce`). Serialize unstamped `live_turn_elapsed_sec` for join catch-up and `> 2 s` drift re-anchoring.

4. **Resolution- & Input-Adaptive LVGL 9 UI (`components/ui_lvgl`):**
   - **NO hardcoded `360x360` coordinates.** Express all layouts using normalized radial/percentage helpers (`px_from_pct(diameter, pct)`) and 3 typography tiers (`<=240px`, `320-390px`, `>=480px`).
   - Query `BoardCapabilities` at init:
     - `!caps.has_psram` -> compact partial LVGL draw buffer (`width * 20` lines). `caps.has_psram` -> generous double draw buffers.
     - `!caps.has_rotary_encoder` -> split center Left (`-1`) / Right (`+1`) tap halves + motion-disambiguated outer annulus (`r >= 35%`) `atan2` scrubbing (`SCRUB_ACTIVE` above tangential travel threshold) so touch-only pucks are 100% playable.
   - Bottom `~70°` (`5..7` o'clock) hosts the 3-pill Mode Dock (`Counters`, `Turn/Dice`, `Pod/QR`); upper/side `~290°` hosts slim opponent arcs (`78-100%` drawn, `62-100%` hitboxes). Focus-then-spin with `5.5 s` idle auto-revert (`30 s` on `Pod/QR`).

5. **Single-Radio Channel Lock & Host-Proxied Zero-App Smartphone Bridge:**
   - SoftAP, Station, and ESP-NOW share one 2.4 GHz radio channel:
     - `LAN_STA_MODE`: Host connects to local Wi-Fi; peers scan channels `1..13` for Host `BEACON` frames and lock onto Host's channel.
     - `OFFLINE_AP_MODE`: Host starts SoftAP pinned to Channel 6 + Captive/QR URL; peers lock to Channel 6.
   - **Sticky Table PIN (`pod_id`):** Default `0x0000` (instant zero-config play). Setting a 4-digit PIN persists in NVS across reboots, drops mismatched packets, and embeds `?pin=XXXX` in the Host QR URL.
   - **8 Physical Dial `writer_slot`s Preserved:** Slots `0..7` are leased by Host (`0`) to ESP-NOW/UDP dials (`1..7`), sticky across lowest-MAC Host failover. Browser tabs do NOT receive `writer_slot` leases or raw binary CRDT frames.
   - Host serves a pre-gzipped vanilla HTML/CSS/JS SPA (`< 16 KB`, zero external CDNs) over HTTP + WebSocket, pushes static-buffer `snprintf` JSON state snapshots, and applies phone target-value intents under Host `writer_slot = 0` authority.
   - **Wi-Fi Task Safety:** Never do heavy parsing or UI calls inside ESP-NOW RX/TX callbacks; push raw frames into a static lock-free/FreeRTOS queue (`xQueueCreateStatic`) and process on the state task.

6. **ISA-Guarded OTA Firmware Updates:**
   - `/api/device-info` and `FirmwareManifestHeader` report `isa` (`riscv32`, `xtensa`), `chip` (`esp32s31`, `esp32s3`, `esp32c3`), and `board_id`, backed by `esp_ota_ops` verification on `POST /api/ota` to prevent cross-flashing across mixed pods.

---

## 2. Verified Hardware Reference & Pinouts (`boards/*`)

### `boards/jc3636f118_s31` — Guition `JC3636F118C-I-YR1` (`ESP32-S31NRV16`, Primary Hardware)
- **ISA / Memory:** 32-bit RISC-V @ 320 MHz, 16 MB Flash (`partitions_16mb_ota.csv`), 16 MB PSRAM.
- **Display:** `ST77916` `360x360` 4-line QSPI (`40 MHz` verified stable).
- **Shared I2C (`SDA = GPIO 11`, `SCL = GPIO 10`):** `CST816S` capacitive touch (`0x15`, `INT = GPIO 8`) + `DRV2605L` haptic driver (`0x5A`).
- **Rotary Encoder (`GPIO 6` / `GPIO 7`):** **Bidirectional pulse encoder** (CW pulses one pin while the other stays idle; CCW pulses the other pin — MUST support directional pulse mode, NOT quadrature-only Gray code!). No push-click switch on the ring.
- **Battery ADC:** `GPIO 55` via `15k / 10k` voltage divider.
- **Build Command (ESP-IDF v6.1+):**
  ```bash
  idf.py -B build_s31 -DBOARD_PROFILE=jc3636f118_s31 --preview set-target esp32s31
  idf.py -B build_s31 -DBOARD_PROFILE=jc3636f118_s31 build
  ```

### `boards/waveshare_18_s3` — Waveshare `ESP32-S3-Knob-Touch-LCD-1.8` / Guition `JC3636K518C`
- **ISA / Memory:** `ESP32-S3R8` Xtensa LX7 @ 240 MHz, 16 MB Flash (`partitions_16mb_ota.csv`), 8 MB PSRAM.
- **Display:** `ST77916` `360x360` QSPI (`CS = 14`, `CLK = 13`, `D0..D3 = 15..18`, `RST = 21`, `BL = 47`).
- **Shared I2C (`SDA = GPIO 11`, `SCL = GPIO 12`):** `CST816` (`0x15`) + `DRV2605` (`0x5A`).
- **Rotary Encoder:** `GPIO 8` / `GPIO 7` (directional pulse type). Battery ADC: `GPIO 1`.
- **Build Command:**
  ```bash
  idf.py -B build_s3_ws -DBOARD_PROFILE=waveshare_18_s3 set-target esp32s3
  idf.py -B build_s3_ws -DBOARD_PROFILE=waveshare_18_s3 build
  ```

### `boards/m5dial_s3` — M5Stack Dial `K130-V11` (Low-RAM & Small-Screen Target)
- **ISA / Memory:** `ESP32-S3FN8` Xtensa LX7 @ 240 MHz, 8 MB Flash (`partitions_8mb_ota.csv`), **0 MB PSRAM** (`512 KB` internal SRAM only).
- **Display:** `GC9A01` `240x240` SPI.
- **Inputs & Power:** `FT3267` touch, quadrature rotary encoder, `GPIO 46` power hold latch (`HIGH` on boot), `GPIO 42` physical bezel button, LEDC piezo buzzer fallback for `play_haptic()`.
- **Build Command:**
  ```bash
  idf.py -B build_s3_m5 -DBOARD_PROFILE=m5dial_s3 set-target esp32s3
  idf.py -B build_s3_m5 -DBOARD_PROFILE=m5dial_s3 build
  ```

### `boards/touch_puck_c3` — Future Guest Puck Stub (`ESP32-C3` / `C6`)
- **ISA / Memory:** 32-bit RISC-V, 4 MB Flash, **0 MB PSRAM**.
- **Display / Input:** `GC9A01` `240x240` SPI, `CST816D` touch-only (`has_rotary_encoder = false` -> motion-disambiguated outer annulus scrubbing + center `-/+` tap halves).

---

## 3. Native Host Simulator & Test Commands

```bash
# Configure & build host tests + SDL2 simulator
cmake -B build_host -G Ninja -DBUILD_TESTING=ON -DBUILD_HOST_SIM=ON
cmake --build build_host

# Run CTest suite (unit + wire + CRDT fuzz + web JSON bridge)
ctest --test-dir build_host --output-on-failure

# Launch 4-dial local UDP mesh + smartphone WebSocket bridge (Seat 0 = Host on :8080)
./build_host/host/sim_sdl2/open_commander_sim --seat 0 --res 360 --host --port 8080 &
./build_host/host/sim_sdl2/open_commander_sim --seat 1 --res 360 &
./build_host/host/sim_sdl2/open_commander_sim --seat 2 --res 240 &
./build_host/host/sim_sdl2/open_commander_sim --seat 3 --res 240 --no-encoder &

# Headless PNG UI render check
./build_host/host/sim_sdl2/open_commander_sim --seat 0 --res 360 --headless-dump /tmp/qa_360.png
```

<!-- Crenet Governance Rules -->
## Studio Governance Standards
This project inherits global Crenet Games standards from the `governance` submodule:
- @[agent-execution-speed](.agents/rules/governance/agent-execution-speed.md)
- @[code-standards](.agents/rules/governance/code-standards.md)
<!-- /Crenet Governance Rules -->
