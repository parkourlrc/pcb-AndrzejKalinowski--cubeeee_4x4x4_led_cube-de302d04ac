# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project

A 4x4x4 multiplexed LED cube ("cubeeee") — electronics, firmware, and mechanical design. Three subprojects:

- `firmware/` — PlatformIO project for a Raspberry Pi Pico 2 (RP2350), Arduino framework with the `earlephilhower` core
- `PCB/cubeeee_PCB/` — KiCad project (schematic PDF export lives alongside the sources)
- `Mcad/` — SolidWorks parts/assemblies (soldering jig, LED layer assembly)

## Firmware commands

Run from `firmware/`. The PlatformIO CLI may not be on PATH; the full path is `%USERPROFILE%\.platformio\penv\Scripts\platformio.exe`.

- Build: `pio run`
- Flash: `pio run -t upload`
- Serial monitor: `pio device monitor` (115200, send newline line endings so commands terminate)

There are no tests or linters.

## Hard constraints

The user interface must work with **no additional hardware, no WiFi (plain Pico 2, not the W), and no software installed on the PC**. The chosen design: the Pico enumerates as a composite USB device — CDC serial + mass storage. A single-file control page (source: `firmware/webui/cube.html`) talks to the cube from Chrome/Edge via the Web Serial API. It must stay a single self-contained file with no external resources, since it is opened from the drive via `file://`.

The page ships inside the firmware: `tools/embed_webui.py` (a PlatformIO `extra_scripts` pre-build hook) generates `webui_html.h` into the build dir, and `syncWebUI()` writes it to `/cube.html` on the drive at boot whenever the content differs. The embedded copy is authoritative — manual edits to the file on the drive are reverted on reboot. To iterate on the UI without reflashing, open the repo copy directly in the browser; Web Serial works the same from any `file://` location.

## Firmware architecture (`firmware/src/main.cpp`, single file)

**Dual-core split.** Core 0 (`setup`/`loop`) only does display multiplexing and must stay timing-clean. Core 1 (`setup1`/`loop1`) runs everything else: serial protocol, mode button, animations. Core 1 waits on the `setupDone` flag before doing work.

**Frame representation.** The whole display is one `uint64_t cubeFrame` — bit index `z*16 + y*4 + x` (z = layer, 0 = bottom). Core 1 writes it, core 0 snapshots it once per multiplex pass. The 64-bit store is not atomic; a torn frame lasts one sub-millisecond pass and is deliberately tolerated — do not add locking.

**Serial protocol** (line-based ASCII, replies `OK`/`ERR`): `ID` identify, `M <n>`/`M?` set/query mode, `F <16 hex digits>` push a frame (uses the same bit layout, nibble LSB = lowest voxel index) and switch to live mode, `B <n>`/`B?` set/query brightness, `C` clear, `S` status. Strictly request/reply, one line each — except `SAVED`, which the firmware emits unsolicited after a settings write, and which the UI's reply queue skips rather than matching to a command. The protocol is also documented in the `README.txt` the firmware writes to its own drive.

**Modes.** Mode 0 (live) displays serial frames; modes 1..8 are built-in patterns — sweep, rain, wave, solid, spin, ripple, twinkle, bounce. Per-mode step delays live in the `MODE_INTERVAL[]` table, which is indexed by `Mode` and must stay the same length as the enum. The physical button (to GND, active low, debounced on core 1) cycles the patterns only and skips live mode, so the cube never looks dead standalone. Adding a mode means extending the `Mode` enum before `MODE_COUNT` and adding a `case` in `stepAnimation()`; the `M` parser and the button both bound themselves by `MODE_COUNT`.

**Brightness and persistent settings.** Brightness (1..16) is the LED on-time in microseconds inside a fixed 16µs per-voxel slot, the remainder being padding — the slot length must stay constant, since dropping the padding instead would leave every LED at the same 1/64 duty and only speed up the refresh. It is stored via `EEPROM` (flash emulation in its own sector, *not* the FatFS partition, so saves don't fight the PC for the USB drive). `EEPROM.commit()` erases+programs with interrupts off and `idleOtherCore()`, so: saves are debounced 1.5 s after the last change, run on core 1, and core 0 blanks the cube and spins in `parkForSave()` first — otherwise core 1 idles it mid-pass and leaves an LED lit through the whole erase.

**USB mass storage.** A 1MB FatFS flash partition (`board_build.filesystem_size` in `platformio.ini`) is exported to the PC via `FatFSUSB`. Ownership rule: while the PC has the drive mounted (`onUsbPlug`), firmware must not touch FatFS; it remounts on `onUsbUnplug`.

**Never write flash-resident data (const arrays, string literals ≥512 bytes per call, the embedded `WEBUI_HTML`) directly to FatFS.** FatFS's whole-sector fast path passes the source pointer straight down to `flash_range_program`, and flash is unreadable (XIP off) while being programmed — the chip hard-wedges (this happened; see `syncWebUI()`). Stage through a RAM buffer in ≤512-byte chunks. Sub-512-byte writes are safe (they go via FatFS's internal RAM sector buffer).

**FS bring-up MUST stay out of `setup()`.** Every FatFS flash write runs with interrupts disabled (~45 ms USB blackout per sector erase), and `FatFSUSB.begin()` disconnects/reconnects USB to register the MSC interface. Doing either during enumeration makes the device never appear on the PC at all (this happened once — don't regress it). `maybeStartFS()` in `loop()` defers `fsSetup()` until `tud_mounted()` reports enumeration finished (or an 8 s timeout for host-less power). Expect the COM port to briefly drop and re-appear once per boot when the MSC interface registers.

**Hardware notes.** LEDs are driven directly from GPIOs (`OUTPUT_8MA`), layers switched by N-MOSFETs, active high. `LAYERS[]` is in wiring order with index 0 = the TOP layer, while the frame uses z = 0 for the bottom — always go through `layerPin(z)`, never index `LAYERS` with a frame z. The mux lights one LED at a time for 10µs — brightness and timing depend on this; don't "optimize" it to light whole layers. `TESTSEQUENCE`/`CHECKPINS` in main.cpp are build-time debug flags (`#if`, not `#ifdef` — they are defined as 0).
