# ESP32-C3 Super Mini — WS2812 + BLE config + audio-reactive speed

Ported from the ESP01 (ESP8266 + WiFi/UDP) version to ESP32-C3, replacing
WiFi/UDP with BLE, and adding an audio envelope input that speeds up the
currently running animation.

## ⚠️ Before you flash — please read

This code was written and reviewed carefully, but **could not be
compiled in this environment** (no network access to fetch the
ESP32 Arduino core / NimBLE-Arduino toolchain here). Please do a
`pio run` build locally first and send back any compiler errors —
most likely spots for a mismatch are the NimBLE-Arduino callback
signatures (they changed between v1.4.x and v2.x; this code targets
**v1.4.x**, pinned in `platformio.ini`).

## Wiring / pin map

| Signal | GPIO | Notes |
|---|---|---|
| WS2812 data out | **GPIO4** | add a 300-500Ω resistor near this pin; no level shifter (3V3 direct) — see note below |
| Audio envelope (analog in) | **GPIO0** (ADC1_CH0) | from your amp/expansion board's analog envelope output, common ground |
| PC817 gate (digital in) | **GPIO1** | "sound present" flag — HIGH = sound. If your opto circuit idles HIGH, flip `AUDIO_GATE_HOLD_MS` logic or add a pulldown, whichever matches your board |
| Status LED | **GPIO8** | onboard blue LED on most Super Mini boards, active-LOW |

GPIO2/8/9 are strapping pins on the C3 — GPIO8 is reused here only as an
*output* after boot, which is safe (strapping is only sampled during
reset). GPIO9 is the BOOT button, read after boot to approve a phone for
firmware updates; do not wire anything else to it. GPIO2 is left free.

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
| 0x31 | WRITE_SINGLE_INP | ADDR(2) DATA(2) — debug/bench only |
| 0x33 | WRITE_BIT_MASK | ADDR(2) BITPOS(1) BITVAL(1) |
| 0x34 | TOGGLE_BIT | ADDR(2) BITPOS(1) 0x00 |
| 0xFE | PING | DATA(2), send 0xFFFF to get a pong back |
| 0xFF | RESTART | 0xFF to trigger reboot |

All frames end with a 2-byte Modbus CRC16 (same algorithm as before).
0x80-0x85 update the firmware, see the next section.

### Firmware updates (OTA)

Only a phone that was approved with the BOOT button can update the firmware.

**First update from a phone:** start the update in the app. When it asks, hold
the BOOT button on the board for 1 second, within 60 seconds. The status LED
blinks very fast while the board is waiting. Later updates need no button.

Press the button only while your own app is asking for it: the press approves
whichever phone is connected at that moment.

**New phone, reinstalled app, or a lost phone:** do the same again. The board
remembers one phone, so the new approval replaces the old one, and a lost phone
can no longer update. No cable is needed and settings are kept. If the BOOT
button is broken, connecting GPIO9 to GND for 1 second does the same. Pressing
BOOT while the board is powering up starts the ROM download mode instead; just
reset it.

Flashing over USB always works and does not remove the approval (erasing the
whole flash does).

How it works: the app keeps a P-256 private key in the Android Keystore. The
board stores only the public key (NVS namespace `otaauth`, key `pubkey`). There
is no secret in this repository or on the board.

| Code | Name | App sends (after ID+FUNC) | Board answers |
|---|---|---|---|
| 0x84 | OTA_CHALLENGE | KEYID(8) = start of SHA-256(public key) | VERSION(1)=1 TRUSTED(1) NONCE(16) |
| 0x85 | OTA_ENROLL | PUBKEY(65), uncompressed point | 0x0000 + 2 = press the button; later 1 = approved, 0 = refused |
| 0x80 | OTA_START | SIZE(4) SHA256(32) SIGNATURE(64) | 0x0000 + 1 = ready, 0 = refused |
| 0x81 | OTA_DATA | data, up to 236 bytes | nothing, or 0x0000 + 0 on failure |
| 0x82 | OTA_END | — | 0x0000 + 1 = accepted and rebooting, 0 = refused |
| 0x83 | OTA_ABORT | — | 0x0000 + 1 |

The signature is ECDSA P-256 with SHA-256, as r and s (32 bytes each), over
`"LEDSTRIP-OTA-1"` + nonce + size (big-endian) + image SHA-256. A nonce works
once and only in the connection that asked for it. At OTA_END the board compares
the received image with the signed hash before making it bootable.

The unsigned OTA_START of older apps and `test_ota.py` is refused with 0.

This protects firmware updates only. Any BLE client can still change settings
or restart the board.

## Register map

### Holding (`u16_hold[]`, size 1024) — config, persisted to NVS

| idx | name | meaning |
|---|---|---|
| 0 | `hold_bits0` | bit0 `manualMode`, bit1 `audioEnable` |
| 1 | `selectedMode` | forced mode when `manualMode`=1 |
| 2 | `frameInterval` | base animation speed (ms) |
| 3 | `modeDuration` | auto-cycle duration (×100ms) |
| 4-5 | `colorHigh/colorLow` | static color 1 (R in low byte of `colorHigh`; G high byte / B low byte of `colorLow`) |
| 6 | `brightness` | 0-255 |
| 7-8 | `colorHigh2/colorLow2` | static color 2, same packing |
| 9 | `audioModeMask` | bit N = mode N is audio-reactive |
| 10 | `audioGain` | percent, 100 = 1× |
| 11 | `audioNoiseFloor` | ADC counts (0-4095) treated as silence |
| 12 | `audioAttackMs` | envelope attack time constant |
| 13 | `audioDecayMs` | envelope decay time constant |
| 14 | `speedMultMin` | percent, floor of the speed range |
| 15 | `speedMultMax` | percent, ceiling of the speed range |
| 16 | `audioBrightMin` | percent, custom-pixel brightness when silent |
| 17 | `audioBrightMax` | percent, custom-pixel brightness when loud |
| 18 | `ledCount` | number of LEDs, 1-300. Out-of-range writes are ignored |
| 19-31 | — | unused |
| 32-631 | custom pixels | two per LED: R in the low byte, then G high byte / B low byte |
| 632-1023 | — | unused |

A write response carries the value now stored, so a rejected `ledCount` shows
up as the old value. Firmware without this register reports 0 for it.

### Input (`u16_input[]`, size 8) — read-only status

| idx | name | meaning |
|---|---|---|
| 0 | `activeMode` | mode actually running now |
| 1-2 | `uptimeLow/High` | seconds since boot, 32-bit split |
| 3 | `bleConnStatus` | 0/1 |
| 4 | `audioLevelRaw` | smoothed envelope (debug/tuning) |
| 5 | `input_bits0` | bit0 `audioGate` (1 = sound present) |

`Mode` enum (0-based): `RAINBOW_CYCLE, COMET, WAVES, COLOR_WIPE,
FAST_SWEEP, DUAL_COMET, METEOR_RAIN, PULSE_TRAILS, RADAR,
SPECTRUM_PHASE, COLOR_MIX_WAVES` (11 modes, indices 0-10), then
`STATIC1`=11, `STATIC2`=12, `CUSTOM_PIXELS`=13. Set the corresponding bit in
`audioModeMask` for any of these you want audio-reactive.

## Audio behaviour recap

- Envelope in on GPIO0 is smoothed with independent attack/decay
  (`audioAttackMs`/`audioDecayMs`), then noise-floor-subtracted and
  gain-scaled, and mapped into the `[speedMultMin, speedMultMax]`
  percent range.
- The PC817 gate on GPIO1 latches "sound present" for 300ms after the
  last HIGH pulse (`AUDIO_GATE_HOLD_MS` in `audio.cpp`) so it doesn't
  flicker between beats.
- When there's no sound (gate low), `audioEnable` is off, or the
  running mode isn't flagged in `audioModeMask`, speed reverts to
  the normal `frameInterval` — as agreed.

## Config persistence

`u16_hold[]` is saved to NVS as a raw byte blob (`Preferences`,
namespace `ledcfg`, key `hold`) whenever a register write lands,
debounced by 1s so rapid slider drags in the app don't hammer flash.
On load, registers missing from a shorter blob get their defaults, and a
`ledCount` outside 1-300 (older firmware saved 0) becomes 120.

## Not implemented yet (by agreement, for a later round)

- Periodic BLE notify/heartbeat (app polls `READ_INPUT_REG` instead)
