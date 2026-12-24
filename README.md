# ESP32-C3 Super Mini — WS2812 + BLE config + audio-reactive speed

Ported from the ESP01 (ESP8266 + WiFi/UDP) version to ESP32-C3, replacing
WiFi/UDP with BLE, and adding an audio envelope input that speeds up the
currently running animation.

## Building

`pio run -e esp32-c3-supermini`. The code targets NimBLE-Arduino **1.4.x** (callback signatures changed in
2.x). `platformio.ini` pins `espressif32@6.10.0` and NimBLE-Arduino 1.4.3.

Host tests, no board needed: `test/host/run.sh` (g++ only).

## Updating and downgrading

- **Keep the strip powered for a minute after an update.** A new firmware is on trial for its first 30 s. If the
  board resets or loses power before that, it goes back to the previous firmware. That rescues a board from an image
  that crashes at start. A restart from the app, or starting another update, ends the trial early.
- **Before going back to 0.1.1, select one of the old modes (0-13).** 0.1.1 stays dark when Gold Twinkle (14) is
  saved, until another mode is chosen. Vintage and Candy Cane (15, 16) fall back to Custom Pixels.
- **A saved brightness of 0 stays 0 after a reboot.** 0.1.1 turned it into 128, so a strip saved at 0 now starts dark.
- **Waves, Mix Waves and Spectrum are up to about 3.5x faster at the fastest speed setting than in 0.1.1**, which
  could not compute them fast enough. Turn the speed down if that is too fast.
- Custom Pixels with audio no longer gets brighter than the brightness setting. Raise the brightness if it looks dimmer.

## Wiring / pin map

| Signal | GPIO | Notes |
|---|---|---|
| WS2812 data out | **GPIO4** | add a 300-500Ω resistor near this pin; no level shifter (3V3 direct) — see note below |
| Audio envelope (analog in) | **GPIO0** (ADC1_CH0) | from your amp/expansion board's analog envelope output, common ground |
| Status LED | **GPIO8** | onboard blue LED on most Super Mini boards, active-LOW |

GPIO2/8/9 are strapping pins on the C3 — GPIO8 is reused here only as an
*output* after boot, which is safe (strapping is only sampled during
reset). GPIO2/9 are left free.

**No level shifter**: run the data line as short as possible, LED #1
close to the board. If you see the first few pixels glitch, the
1N4148-in-series-with-5V trick mentioned earlier in our chat is a
no-extra-parts fix.

**Power**: size your 5V supply for your actual LED count/brightness cap,
not full-white theoretical max — set `u16_brightness` accordingly.

The LED count is holding register 18 (`ledCount`, 1-300, default 120). Set it
from the app; it applies immediately and is saved to NVS. The limits are in
`src/led_config.h`. Raising the count raises the current draw: a WS2812 takes
up to about 60 mA at full white, so 300 LEDs can ask for about 18 A.

## BLE

- Device name: `LED-Strip-01` (change in `credentials.h`)
- Service UUID: `6e400001-b5a3-f393-e0a9-e50e24dcca9e`
- Write characteristic (app → device): `6e400002-...` — Write / Write-without-response
- Notify characteristic (device → app): `6e400003-...` — Notify

### Framing

Every Modbus-style frame (built in `protocol.cpp`) is wrapped with a
1-byte length prefix before going over BLE:

```
first chunk  : [totalLen][frame bytes...]
later chunks : [frame bytes...]           (only if it didn't fit in one write/notify)
```

If your app negotiates a large MTU (device offers up to 247), everything
fits in a single write/notify and you never see a "later chunk". If MTU
negotiation fails, the device automatically falls back to sending/
receiving in pieces — **your mobile app needs to implement the same
1-byte-length-prefix + continuation scheme** on both directions.

### Function codes

| Code | Name | Frame (after ID+FUNC) |
|---|---|---|
| 0x03 | READ_HOLD_REG | START(2) QTY(2) |
| 0x04 | READ_INPUT_REG | START(2) QTY(2) |
| 0x06 | WRITE_SINGLE_REG | ADDR(2) DATA(2) |
| 0x10 | WRITE_MULTI_REG | START(2) QTY(2) BYTECOUNT(1) DATA(2×QTY) |
| 0x33 | WRITE_BIT_MASK | ADDR(2) BITPOS(1) BITVAL(1) |
| 0x34 | TOGGLE_BIT | ADDR(2) BITPOS(1) 0x00 |
| 0xFE | PING | DATA(2), send 0xFFFF to get a pong back |
| 0xFF | RESTART | 0xFF to trigger reboot |

WRITE_MULTI_REG stores the values that are really in the frame; the reply's quantity says how many were accepted.
A read returns at most 123 registers; the reply's quantity says how many it holds.

All frames end with a 2-byte Modbus CRC16 (same algorithm as before).
`OTA_START/DATA/END/ABORT` (0x80-0x83) update the firmware over BLE, see
`src/ota_ble.cpp` and `test_ota.py`. The strip is dark while an update is being received; if no data arrives
for 15 s the animation resumes. An image with missing data is refused.

## Register map

### Holding (`u16_hold[]`, size 1024) — config, persisted to NVS

| idx | name | meaning |
|---|---|---|
| 0 | `hold_bits0` | bit0 `manualMode`, bit1 `audioEnable` |
| 1 | `selectedMode` | forced mode when `manualMode`=1. Writing it sets `manualMode`. Unknown modes are ignored |
| 2 | `frameInterval` | base animation speed (ms), 5-200. Other values are moved into that range |
| 3 | `modeDuration` | auto-cycle duration (×100ms), 10-36000 (1 s to 1 h), limited the same way. Auto-cycle skips the static and custom modes |
| 4-5 | `colorHigh/colorLow` | static color 1 (R in low byte of `colorHigh`; G high byte / B low byte of `colorLow`) |
| 6 | `brightness` | 0-255 |
| 7-8 | `colorHigh2/colorLow2` | static color 2, same packing |
| 9 | `audioModeMask` | bit N = mode N is audio-reactive, bit 15 = mode 15 and all later ones. 0 = every mode |
| 10 | `audioGain` | percent, 100 = 1×, 0 = no reaction |
| 11 | `audioNoiseFloor` | ADC counts (0-4095) treated as silence |
| 12 | `audioAttackMs` | envelope attack time constant |
| 13 | `audioDecayMs` | envelope decay time constant |
| 14 | `speedMultMin` | percent, floor of the speed range |
| 15 | `speedMultMax` | percent, ceiling of the speed range |
| 16 | `audioBrightMin` | percent, custom-pixel brightness when silent, at most `brightness` |
| 17 | `audioBrightMax` | percent, custom-pixel brightness when loud, at most `brightness` |
| 18 | `ledCount` | number of LEDs, 1-300. Out-of-range writes are ignored |
| 19-31 | — | unused |
| 32-631 | custom pixels | two per LED: R in the low byte, then G high byte / B low byte |
| 632-1023 | — | unused |

A write response carries the value now stored, so a rejected `ledCount` or `selectedMode` shows
up as the old value. Firmware without this register reports 0 for it.

### Input (`u16_input[]`, size 8) — read-only status

| idx | name | meaning |
|---|---|---|
| 0 | `activeMode` | mode actually running now |
| 1-2 | `uptimeLow/High` | seconds since boot, 32-bit split |
| 3 | `bleConnStatus` | 0/1 |
| 4 | `audioLevelRaw` | smoothed envelope (debug/tuning) |
| 5 | `input_bits0` | bit0 `audioGate` (1 = sound present), bit1 `otaUpdating` |
| 6 | `modeCount` | number of modes in this firmware; 0 in 0.1.1 and older, which have 14 |

`Mode` enum (0-based, `src/led_config.h`): `RAINBOW_CYCLE, COMET, WAVES, COLOR_WIPE,
FAST_SWEEP, DUAL_COMET, METEOR_RAIN, PULSE_TRAILS, RADAR,
SPECTRUM_PHASE, COLOR_MIX_WAVES` (0-10), `STATIC1`=11, `STATIC2`=12, `CUSTOM_PIXELS`=13, then the Christmas modes:

| Mode | Name | Looks like |
|---|---|---|
| 14 | `CHRISTMAS_GOLD` | dim amber glow, single LEDs sparkle in gold and warm white |
| 15 | `CHRISTMAS_VINTAGE` | red, green, blue, amber and warm white bulbs, each dimming on its own |
| 16 | `CHRISTMAS_CANDY` | four red, four white, gliding along the strip |

The numbers are saved in flash and used by the app: only append new modes. The colours are in `src/christmas.h`.

## Audio behaviour recap

- Envelope in on GPIO0 is smoothed with independent attack/decay
  (`audioAttackMs`/`audioDecayMs`), then noise-floor-subtracted and
  gain-scaled, and mapped into the `[speedMultMin, speedMultMax]`
  percent range.
- "Sound present" is decided in software: the envelope must be 50 counts above `audioNoiseFloor`. It stays
  latched for 300ms (`AUDIO_GATE_HOLD_MS` in `audio.cpp`) so it doesn't flicker between beats.
- When there's no sound, `audioEnable` is off, or the
  running mode isn't flagged in `audioModeMask`, speed reverts to
  the normal `frameInterval` — as agreed.

## Config persistence

`u16_hold[]` is saved to NVS as a raw byte blob (`Preferences`,
namespace `ledcfg`, key `hold`) whenever a register write lands,
debounced by 1s so rapid slider drags in the app don't hammer flash, but at the latest after 10s. A failed
write is retried up to 5 times, 10s apart. Pending changes are saved before a restart command or OTA reboot.
On load, registers missing from a shorter blob get their defaults, and a
`ledCount` outside 1-300 (older firmware saved 0) becomes 120.

## Not implemented yet (by agreement, for a later round)

- Periodic BLE notify/heartbeat (app polls `READ_INPUT_REG` instead)
