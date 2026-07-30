// Andrzej Kalinowski 2026
// 4x4x4 LED Cube firmware
// N-mosfet transistors for layers
// LEDs driven directly from GPIO pins
// Serial port for communication with the configuration web interface
// The offline webinterface is "hosted" on mass storage USB, using FatFSUSB

#include <Arduino.h>
#include <EEPROM.h>
#include <FatFS.h>
#include <FatFSUSB.h>
#include <tusb.h>
#include "webui_html.h" // generated from webui/cube.html by tools/embed_webui.py

#define CUBE_SIZE 4

#define TESTSEQUENCE 0
#define CHECKPINS 0

// Pin defines
// LEDs pins
const uint8_t LEDs[CUBE_SIZE][CUBE_SIZE] = {
  { 13, 14, 15, 19 },
  { 9, 12, 16, 20 },
  { 4, 5, 17, 21 },
  { 3, 2, 18, 22 }
};
// Layers pins, in wiring order: LAYERS[0] drives the TOP layer of the cube.
// The frame uses z = 0 for the bottom layer, so use layerPin() to go from a
// frame layer to the pin that lights it - never index LAYERS with z directly.
const uint8_t LAYERS[CUBE_SIZE] = { 7, 8, 10, 11 }; // Layers are active high

static inline uint8_t layerPin(int z) { return LAYERS[CUBE_SIZE - 1 - z]; }
// Mode button: wire between this pin and GND (internal pull-up, active low)
const uint8_t BUTTON_PIN = 26;

// -----------------------------------------------------------------------------
// Cube frame
//
// One bit per voxel, packed into a uint64_t: bit index = z*16 + y*4 + x
// where z = layer (0 = bottom), y = row (first index of LEDs[][]), x = column.
// The "F" serial command uses the same layout: 16 hex digits, digit h holds
// voxels h*4 .. h*4+3 (nibble LSB = lowest voxel index).
//
// Written by core 1, read by core 0. A 64-bit store isn't atomic here, but the
// worst case is a single torn multiplex pass (<1 ms) - not visible.
// -----------------------------------------------------------------------------
volatile uint64_t cubeFrame = 0;

static inline uint64_t voxelBit(int x, int y, int z) {
  return 1ULL << (z * 16 + y * 4 + x);
}

// Modes. LIVE displays whatever was last received over serial; the others are
// built-in animations. The button only cycles through the animations.
enum Mode : uint8_t {
  MODE_LIVE = 0,
  MODE_SWEEP,
  MODE_RAIN,
  MODE_WAVE,
  MODE_SOLID,
  MODE_SPIN,
  MODE_RIPPLE,
  MODE_TWINKLE,
  MODE_BOUNCE,
  MODE_COUNT
};
volatile uint8_t mode = MODE_SWEEP;
volatile bool modeChanged = true;

// -----------------------------------------------------------------------------
// Brightness
//
// Each voxel gets a fixed BRIGHTNESS_MAX-microsecond slot in the multiplex
// pass; brightness is how much of that slot the LED is actually on, the rest
// is padding. Keeping the slot length fixed is the point: if the off-time were
// simply dropped, every LED would still be lit 1/64 of the time and nothing
// would get dimmer, it would only refresh faster.
// -----------------------------------------------------------------------------
const uint8_t BRIGHTNESS_MAX = 16;   // = full on-time, same duty cycle as before
const uint8_t BRIGHTNESS_MIN = 1;
volatile uint8_t brightness = BRIGHTNESS_MAX;

volatile bool setupDone = false;
volatile bool usbDrivePlugged = false;

// Core 1 asks core 0 to park the display while flash is being written, so no
// LED is left stuck on for the ~50 ms the erase+program takes
volatile bool saveRequest = false;
volatile bool displayParked = false;

// Filesystem bring-up milestones, reported by the "S" status command so a
// stall or failure inside fsSetup() can be located from the serial side
volatile bool fsSetupRan = false;    // fsSetup() finished
volatile bool fsMounted = false;     // FatFS mounted OK
volatile bool usbDriveStarted = false; // FatFSUSB.begin() returned true

// -----------------------------------------------------------------------------
// USB mass storage
//
// The FatFS flash partition (size set in platformio.ini) is exposed to the PC
// as a small USB drive. The control page (cube.html) will live on it. While
// the PC has the drive mounted it owns the blocks, so we must not touch the
// filesystem from firmware in that window.
// -----------------------------------------------------------------------------

// PC mounted the drive - hands off the filesystem
void onUsbPlug(uint32_t) {
  usbDrivePlugged = true;
  FatFS.end();
}

// PC ejected/unplugged - remount to pick up whatever it wrote
void onUsbUnplug(uint32_t) {
  usbDrivePlugged = false;
  FatFS.begin();
}

// We only touch the filesystem during setup(), so it is always safe for the
// PC to take the drive
bool usbDriveReady(uint32_t) {
  return true;
}

// Keep /cube.html on the drive in sync with the copy embedded in this build.
// The firmware copy is authoritative: manual edits on the drive get reverted
// on the next boot.
void syncWebUI() {
  const size_t len = sizeof(WEBUI_HTML) - 1;

  bool same = false;
  File f = FatFS.open("/cube.html", "r");
  if (f && (size_t)f.size() == len) {
    same = true;
    uint8_t buf[256];
    size_t off = 0;
    while (off < len) {
      int n = f.read(buf, sizeof(buf));
      if (n <= 0 || memcmp(buf, WEBUI_HTML + off, n) != 0) {
        same = false;
        break;
      }
      off += n;
    }
  }
  if (f) f.close();

  if (!same) {
    File w = FatFS.open("/cube.html", "w");
    if (w) {
      // WEBUI_HTML lives in flash (XIP). Writes of >=512 bytes take FatFS's
      // whole-sector fast path, which hands the source pointer directly to
      // flash_range_program - and flash is unreadable while being programmed,
      // so the chip locks up. Stage through a RAM buffer in sub-sector chunks.
      uint8_t buf[512];
      size_t off = 0;
      while (off < len) {
        size_t n = len - off < sizeof(buf) ? len - off : sizeof(buf);
        memcpy(buf, WEBUI_HTML + off, n);
        if (w.write(buf, n) != n) break;
        off += n;
      }
      w.close();
    }
  }
}

// WARNING: must not run during USB enumeration. Every FatFS flash write
// happens with interrupts disabled (stalling USB for ~45 ms per sector erase)
// and FatFSUSB.begin() disconnects/reconnects USB to register the MSC
// interface. Called deferred from loop() once USB is up - see maybeStartFS().
void fsSetup() {
  Serial.println("FS: mounting");
  bool ok = FatFS.begin();
  if (!ok) {
    // First boot: the partition has no filesystem yet
    Serial.println("FS: mount failed, formatting");
    FatFS.format();
    ok = FatFS.begin();
  }
  fsMounted = ok;
  Serial.println(ok ? "FS: mounted" : "FS: mount FAILED");

  if (ok) {
    Serial.println("FS: syncing cube.html");
    syncWebUI();

    if (!FatFS.exists("/README.txt")) {
      File f = FatFS.open("/README.txt", "w");
      if (f) {
        f.println("cubeeee - 4x4x4 LED cube");
        f.println();
        f.println("This drive lives on the cube's flash. cube.html (the control page)");
        f.println("is put here by the firmware itself - open it in Chrome/Edge and");
        f.println("connect via Web Serial. Edits to it are reverted on reboot.");
        f.println();
        f.println("Serial protocol (115200 baud, one command per line):");
        f.println("  ID                -> identify");
        f.println("  M <n>             -> set mode (0=live, 1=sweep, 2=rain, 3=wave,");
        f.println("                       4=solid, 5=spin, 6=ripple, 7=twinkle,");
        f.println("                       8=bounce)");
        f.println("  M?                -> query current mode");
        f.println("  F <16 hex digits> -> push a frame and switch to live mode");
        f.println("                       bit z*16+y*4+x, digit h = voxels h*4..h*4+3");
        f.println("  B <n>             -> brightness 1-16 (saved to flash, kept");
        f.println("                       across power cycles); B? queries it");
        f.println("  C                 -> clear (all off, live mode)");
        f.println("  S                 -> status (uptime, fs/drive state)");
        f.close();
      }
    }
  }

  FatFSUSB.onPlug(onUsbPlug);
  FatFSUSB.onUnplug(onUsbUnplug);
  FatFSUSB.driveReady(usbDriveReady);
  Serial.println("FS: registering USB drive (port will briefly drop)");
  usbDriveStarted = FatFSUSB.begin();
  fsSetupRan = true;
  Serial.println(usbDriveStarted ? "FS: USB drive registered" : "FS: FatFSUSB.begin FAILED");
}

// -----------------------------------------------------------------------------
// Persistent settings (brightness)
//
// EEPROM here is flash emulation: its own 4 KB sector, separate from the FatFS
// partition, so saving does not fight the PC for the USB drive the way writing
// a file on it would. commit() erases and reprograms that sector with
// interrupts off and the other core idled (~50 ms), which is also why saves
// are debounced instead of following every slider step.
// -----------------------------------------------------------------------------
const int EEPROM_SIZE = 256;
const uint8_t SETTINGS_MAGIC = 0xC3; // marks the sector as ours, not erased flash
const int ADDR_MAGIC = 0;
const int ADDR_BRIGHTNESS = 1;

volatile bool settingsDirty = false;
volatile uint32_t settingsTouched = 0; // millis() of the last change

void loadSettings() {
  EEPROM.begin(EEPROM_SIZE); // read-only: copies the sector into RAM
  if (EEPROM.read(ADDR_MAGIC) == SETTINGS_MAGIC) {
    uint8_t b = EEPROM.read(ADDR_BRIGHTNESS);
    if (b >= BRIGHTNESS_MIN && b <= BRIGHTNESS_MAX) brightness = b;
  }
}

// Runs on core 1. Waits for core 0 to blank the cube before touching flash -
// EEPROM.commit() idles core 0 mid-pass, which would otherwise leave one LED
// and its layer switched on for the whole erase.
void saveSettings() {
  saveRequest = true;
  uint32_t t0 = millis();
  while (!displayParked && millis() - t0 < 50) tight_loop_contents();

  EEPROM.write(ADDR_MAGIC, SETTINGS_MAGIC);
  EEPROM.write(ADDR_BRIGHTNESS, brightness);
  EEPROM.commit();

  saveRequest = false;
}

// Settle time so dragging the slider writes flash once, not once per step
void maybeSaveSettings() {
  if (!settingsDirty || millis() - settingsTouched < 1500) return;
  settingsDirty = false;
  saveSettings();
  Serial.println("SAVED");
}

// -----------------------------------------------------------------------------
// Core 0: setup + display multiplexing
// -----------------------------------------------------------------------------

void setup() {
  Serial.begin(115200);

  loadSettings(); // flash read only - safe this early, unlike the FatFS setup

  // Initialize pins
  for(int i = 0 ; i < CUBE_SIZE; i++) {
    pinMode(LAYERS[i], OUTPUT_8MA);
    digitalWrite(LAYERS[i], LOW); // Layers are active high
    for(int j = 0 ; j < CUBE_SIZE; j++) {
      pinMode(LEDs[i][j], OUTPUT_12MA);
      digitalWrite(LEDs[i][j], LOW);
    }
  }

#if CHECKPINS
  // In pin-check mode core 0 steps the voxels, so it owns the button. Set the
  // pull-up here rather than waiting on setup1(), or the first reads float.
  pinMode(BUTTON_PIN, INPUT_PULLUP);
#endif

  setupDone = true;
}

// Deferred filesystem + USB-drive bring-up. Runs fsSetup() once, after the PC
// finished enumerating us (tud_mounted), or after a timeout when powered from
// a plain USB supply with no host.
void maybeStartFS() {
  static bool started = false;
  if (started) return;
  // 4 s after enumeration so Windows finishes its CDC driver install before
  // FatFSUSB.begin() bounces the connection; 10 s hard fallback for host-less
  // power supplies
  if ((tud_mounted() && millis() > 4000) || millis() > 10000) {
    started = true;
    fsSetup();
  }
}

// Blank every output and stand still while core 1 writes flash. Both cores
// must be quiet: the erase runs with XIP off and core 1 idles this one at an
// arbitrary point, so whatever was lit would stay lit for ~50 ms.
void parkForSave() {
  if (!saveRequest) return;
  for (int i = 0; i < CUBE_SIZE; i++) {
    digitalWrite(LAYERS[i], LOW);
    for (int j = 0; j < CUBE_SIZE; j++) digitalWrite(LEDs[i][j], LOW);
  }
  displayParked = true;
  while (saveRequest) tight_loop_contents();
  displayParked = false;
}

void loop() {
  maybeStartFS();
  parkForSave();


  // Testing stuff:
#if TESTSEQUENCE
  // Test sequence: light up each LED in the cube one by one
  for(int i = 6 ; i < 40; i++) {
    Serial.print(i);
    digitalWrite(i, HIGH);
    delay(5000);
    digitalWrite(i, LOW);
    delay(5000);
    Serial.print("Pin ");
  }
#endif
#if CHECKPINS
  // Pin check: hold one voxel lit and advance to the next on every button
  // press, so you can compare what lights up against what is printed. A layer
  // has to be enabled for its LEDs to have a return path, so the layer FET is
  // driven alongside the LED pin. Core 0 owns the button here - core 1's
  // handleButton() is compiled out in this mode.
  static int voxel = 0;
  static bool lit = false;
  static bool stable = HIGH;
  static bool lastRead = HIGH;
  static uint32_t lastChange = 0;

  const int z = voxel / 16, y = (voxel / 4) % CUBE_SIZE, x = voxel % CUBE_SIZE;

  if (!lit) {
    lit = true;
    Serial.printf("voxel %2d: z=%d y=%d x=%d -> layer pin %d, LED pin %d\n",
                  voxel, z, y, x, layerPin(z), LEDs[y][x]);
    digitalWrite(layerPin(z), HIGH);
    digitalWrite(LEDs[y][x], HIGH);
  }

  bool r = digitalRead(BUTTON_PIN);
  if (r != lastRead) {
    lastRead = r;
    lastChange = millis();
  }
  if (millis() - lastChange > 30 && r != stable) {
    stable = r;
    if (stable == LOW) { // pressed: step to the next voxel
      digitalWrite(LEDs[y][x], LOW);
      digitalWrite(layerPin(z), LOW);
      voxel = (voxel + 1) & 63;
      lit = false;
    }
  }
#endif

  // Main multiplexing loop
#if !TESTSEQUENCE && !CHECKPINS
  uint64_t f = cubeFrame; // snapshot so one pass shows one frame
  const uint8_t on = brightness;              // on-time per voxel, microseconds
  const uint8_t off = BRIGHTNESS_MAX - on;    // padding, keeps the slot length fixed
  for(int k = 0 ; k < CUBE_SIZE; k++) {
    digitalWrite(layerPin(k), HIGH);
    for(int i = 0 ; i < CUBE_SIZE; i++) {
      for(int j = 0 ; j < CUBE_SIZE; j++) {
        digitalWrite(LEDs[i][j], (f >> (k * 16 + i * 4 + j)) & 1);
        delayMicroseconds(on);
        digitalWrite(LEDs[i][j], LOW);
        if (off) delayMicroseconds(off);
      }
    }
    digitalWrite(layerPin(k), LOW);
  }
#endif
}

// -----------------------------------------------------------------------------
// Serial protocol (runs on core 1)
// -----------------------------------------------------------------------------

int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

void setMode(uint8_t m) {
  mode = m;
  modeChanged = true;
}

void handleCommand(char *cmd) {
  switch (toupper(cmd[0])) {
    case 'I': // ID
      Serial.println("CUBEEEE 4x4x4 v1");
      break;

    case 'F': { // F <16 hex digits> - full frame, switches to live mode
      uint64_t f = 0;
      int n = 0;
      for (char *p = cmd + 1; *p; p++) {
        if (*p == ' ') continue;
        int d = hexVal(*p);
        if (d < 0 || n == 16) { n = -1; break; }
        f |= (uint64_t)d << (n * 4);
        n++;
      }
      if (n != 16) {
        Serial.println("ERR frame: expected 16 hex digits");
        return;
      }
      mode = MODE_LIVE;
      cubeFrame = f;
      Serial.println("OK");
      break;
    }

    case 'M': { // M <n> set mode, M? query
      char *p = cmd + 1;
      while (*p == ' ') p++;
      if (*p == '?') {
        Serial.print("M ");
        Serial.println(mode);
      } else if (*p >= '0' && *p < '0' + MODE_COUNT && p[1] == 0) {
        setMode(*p - '0');
        Serial.println("OK");
      } else {
        Serial.print("ERR mode: expected 0-");
        Serial.println(MODE_COUNT - 1);
      }
      break;
    }

    case 'B': { // B <n> set brightness, B? query
      char *p = cmd + 1;
      while (*p == ' ') p++;
      if (*p == '?') {
        Serial.print("B ");
        Serial.println(brightness);
        break;
      }
      int v = 0;
      char *d = p;
      for (; *d >= '0' && *d <= '9'; d++) v = v * 10 + (*d - '0');
      if (d == p || *d != 0 || v < BRIGHTNESS_MIN || v > BRIGHTNESS_MAX) {
        Serial.print("ERR brightness: expected ");
        Serial.print(BRIGHTNESS_MIN);
        Serial.print("-");
        Serial.println(BRIGHTNESS_MAX);
        break;
      }
      brightness = (uint8_t)v;
      settingsDirty = true;      // written to flash once the slider settles
      settingsTouched = millis();
      Serial.println("OK");
      break;
    }

    case 'C': // clear
      mode = MODE_LIVE;
      cubeFrame = 0;
      Serial.println("OK");
      break;

    case 'S': // status - where did the FS bring-up get to?
      Serial.print("S up=");
      Serial.print(millis());
      Serial.print(" fsRun=");
      Serial.print(fsSetupRan ? 1 : 0);
      Serial.print(" mount=");
      Serial.print(fsMounted ? 1 : 0);
      Serial.print(" drive=");
      Serial.print(usbDriveStarted ? 1 : 0);
      Serial.print(" plugged=");
      Serial.print(usbDrivePlugged ? 1 : 0);
      Serial.print(" bright=");
      Serial.println(brightness);
      break;

    default:
      Serial.println("ERR unknown command");
  }
}

void handleSerial() {
  static char buf[32];
  static uint8_t len = 0;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (len) {
        buf[len] = 0;
        handleCommand(buf);
        len = 0;
      }
    } else if (len < sizeof(buf) - 1) {
      buf[len++] = c; // overlong lines get truncated and rejected as ERR
    }
  }
}

// -----------------------------------------------------------------------------
// Mode button (runs on core 1)
// -----------------------------------------------------------------------------

void handleButton() {
  static bool stable = HIGH;
  static bool lastRead = HIGH;
  static uint32_t lastChange = 0;

  bool r = digitalRead(BUTTON_PIN);
  if (r != lastRead) {
    lastRead = r;
    lastChange = millis();
  }
  if (millis() - lastChange > 30 && r != stable) {
    stable = r;
    if (stable == LOW) { // pressed: next animation (skips live mode)
      uint8_t m = mode + 1;
      if (m >= MODE_COUNT) m = MODE_LIVE + 1;
      setMode(m);
    }
  }
}

// -----------------------------------------------------------------------------
// Built-in animations (run on core 1)
// -----------------------------------------------------------------------------

// Step delay per mode, milliseconds. Index by Mode; live and solid never step
// on a schedule, their entries are just placeholders.
static const uint16_t MODE_INTERVAL[MODE_COUNT] = {
  0,    // live
  100,  // sweep
  80,   // rain
  120,  // wave
  500,  // solid (static)
  110,  // spin
  130,  // ripple
  90,   // twinkle
  100   // bounce
};

void stepAnimation() {
  static uint32_t last = 0;
  static uint64_t frame = 0;
  static int sweepIdx = 0;
  static int wavePos = 0, waveDir = 1;
  static int spinPhase = 0;
  static int ripplePos = 0, rippleDir = 1;
  // x and y start apart on purpose: same start plus same speed keeps them
  // equal forever, which traces a diagonal instead of a bounce
  static int bx = 0, by = 2, bz = 0;
  static int bdx = 1, bdy = 1, bdz = 1;
  static uint8_t tick = 0;

  if (mode == MODE_LIVE) return; // serial owns the frame

  if (modeChanged) {
    modeChanged = false;
    frame = 0;
    sweepIdx = 0;
    wavePos = 0;
    waveDir = 1;
    spinPhase = 0;
    ripplePos = 0;
    rippleDir = 1;
    bx = 0; by = 2; bz = 0;
    bdx = 1; bdy = 1; bdz = 1;
    tick = 0;
    last = 0; // step immediately
  }

  const uint32_t interval = MODE_INTERVAL[mode];
  uint32_t now = millis();
  if (last != 0 && now - last < interval) return;
  last = now;

  switch (mode) {
    case MODE_SWEEP: // toggle voxels one by one - fills the cube, then empties it
      frame ^= 1ULL << sweepIdx;
      sweepIdx = (sweepIdx + 1) & 63;
      break;

    case MODE_RAIN: // drops fall from the top layer to the bottom
      frame >>= 16;
      for (int i = 0; i < 2; i++) {
        if (random(3) == 0) frame |= voxelBit(random(4), random(4), 3);
      }
      break;

    case MODE_WAVE: // a full layer bouncing up and down
      frame = 0xFFFFULL << (wavePos * 16);
      wavePos += waveDir;
      if (wavePos == 0 || wavePos == CUBE_SIZE - 1) waveDir = -waveDir;
      break;

    case MODE_SOLID: // every voxel on - static, useful for checking the build
      frame = ~0ULL;
      break;

    case MODE_SPIN: { // a vertical blade sweeping around the cube's axis
      // Four lines through the middle of the x/y grid, bit index y*4+x: row,
      // diagonal, column, anti-diagonal. Multiplying by the layer stride
      // stamps the same shape onto all four layers.
      static const uint16_t BLADE[4] = { 0x00F0, 0x8421, 0x2222, 0x1248 };
      frame = (uint64_t)BLADE[spinPhase] * 0x0001000100010001ULL;
      spinPhase = (spinPhase + 1) & 3;
      break;
    }

    case MODE_RIPPLE: { // a shell growing out of the centre and collapsing back
      // On doubled coordinates the centre sits at (3,3,3), so every voxel is
      // an odd offset away and the squared distance can only be one of four
      // values - one per shell, no rounding needed.
      static const int SHELL[CUBE_SIZE] = { 3, 11, 19, 27 };
      frame = 0;
      for (int z = 0; z < CUBE_SIZE; z++) {
        for (int y = 0; y < CUBE_SIZE; y++) {
          for (int x = 0; x < CUBE_SIZE; x++) {
            const int dx = 2 * x - 3, dy = 2 * y - 3, dz = 2 * z - 3;
            if (dx * dx + dy * dy + dz * dz == SHELL[ripplePos]) {
              frame |= voxelBit(x, y, z);
            }
          }
        }
      }
      ripplePos += rippleDir;
      if (ripplePos == 0 || ripplePos == CUBE_SIZE - 1) rippleDir = -rippleDir;
      break;
    }

    case MODE_TWINKLE: // a handful of random voxels, redrawn every step
      frame = 0;
      for (int i = 0; i < 8; i++) frame |= voxelBit(random(4), random(4), random(4));
      break;

    case MODE_BOUNCE: { // one voxel ricocheting off the walls
      bx += bdx;
      if (bx < 0 || bx >= CUBE_SIZE) { bdx = -bdx; bx += 2 * bdx; }
      by += bdy;
      if (by < 0 || by >= CUBE_SIZE) { bdy = -bdy; by += 2 * bdy; }
      // z advances at half speed, otherwise all three axes turn together and
      // the voxel just retraces one diagonal forever
      if (tick & 1) {
        bz += bdz;
        if (bz < 0 || bz >= CUBE_SIZE) { bdz = -bdz; bz += 2 * bdz; }
      }
      frame = voxelBit(bx, by, bz);
      break;
    }
  }

  tick++;

  cubeFrame = frame;
}

// -----------------------------------------------------------------------------
// Core 1: serial, button, animations
// -----------------------------------------------------------------------------

void setup1() {
  pinMode(BUTTON_PIN, INPUT_PULLUP);
}

void loop1() {
  if (!setupDone) return;
  handleSerial();
  maybeSaveSettings();
#if !CHECKPINS
  // Pin-check mode drives the cube straight from core 0 and uses the button to
  // step voxels, so mode cycling and animations stay out of the way.
  handleButton();
  stepAnimation();
#endif
}
