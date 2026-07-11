# Cubeeee — 4x4x4 LED Cube

<!-- One-paragraph project description + a hero photo/render -->

## Project foundations

- Designing and fabricating a 4x4x4 multiplexed LED Cube
- Simple, well documented project
- Eventually custom pcb
- Mechanical and electronics project
- Firmware development

## Repository layout

<!-- Short table/list: firmware/, PCB/, Mcad/, images/ -->

## PCB

<!-- Overview: Pico 2 carrier board, layer MOSFET drivers, direct GPIO column drive -->

### Schematic

<!-- Link to schematic.pdf, key design decisions -->

### Fabrication

<!-- Gerber location, board specs (2-layer, dimensions), ordering notes -->

## Mechanical

<!-- SolidWorks parts overview, soldering jig (images/soldering_jig.png) -->

## Assembly

<!-- LED preparation, layer soldering with the jig, mounting the cube to the PCB -->

## Firmware

<!-- Pico 2 (RP2350), PlatformIO + Arduino (earlephilhower core) -->

### Building and flashing

<!-- pio run / pio run -t upload -->

### Architecture

<!-- Dual-core split, frame representation, USB composite device (CDC + mass storage) -->

## Usage

### Web UI

<!-- cube.html from the cube's own USB drive, Chrome/Edge Web Serial -->

### Serial protocol

<!-- Command table: ID, M, F, C, S -->

### Mode button

<!-- Cycles built-in animations -->

## License

<!-- Pick a license -->
