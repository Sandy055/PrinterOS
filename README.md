# PrinterOS

Embedded control software for FDM 3D printers. Parses G-code instructions, converts them into stepper motor step sequences via motion planning, and manages real-time print execution with a multithreaded architecture using POSIX signal handling for pause/resume/abort.

## Architecture

```
PrinterOS/
├── src/
│   ├── core/
│   │   ├── GCodeParser.h        — G-code lexer and command extraction
│   │   ├── MotionController.h   — Step planning, Bresenham interpolation, validation
│   │   ├── PrintEngine.h        — Multithreaded print orchestrator with signal handling
│   │   └── SerialProtocol.h     — Host-to-printer serial framing and checksums
│   ├── ui/
│   │   ├── main.cpp             — Qt bridge class exposing engine to QML
│   │   └── Main.qml             — Printer dashboard UI with temp gauges & G-code preview
│   └── main_cli.cpp             — CLI entry point
├── tests/
│   └── test_all.cpp             — 24 unit tests
├── samples/
│   └── calibration_cube.gcode   — Test print file
├── CMakeLists.txt
└── README.md
```

## Core Systems

**G-code Parser** reads printer instruction files line by line, strips comments, extracts command types (G0/G1 moves, M104/M140 temperatures, G28 home), and detects layer boundaries from Z-height changes. Tracks total distance, extrusion, and print bounds.

**Motion Controller** converts move commands into stepper motor step counts using configurable steps-per-mm calibration constants. Uses Bresenham-style interpolation to synchronize multi-axis moves so all axes finish simultaneously. Validates commands against print volume bounds and homing state.

**Print Engine** orchestrates job execution across two concurrent threads: a command execution thread processing G-code sequentially, and a temperature monitoring thread simulating thermal control. POSIX signal handlers (SIGUSR1/SIGUSR2/SIGINT) enable external pause/resume/abort. Thread synchronization uses mutex + condition variable for the pause mechanism and atomic flags for lock-free status checks.

**Serial Protocol** frames commands with line numbers and XOR checksums for error detection over USB serial links. Parses printer responses (ok/error/busy/temperature) and implements flow control to prevent microcontroller buffer overflow.

## Build

```bash
g++ -std=c++17 -O2 -pthread -I src src/main_cli.cpp -o printeros
g++ -std=c++17 -O2 -pthread -I src tests/test_all.cpp -o run_tests
```

## Usage

```bash
./printeros samples/calibration_cube.gcode
./printeros samples/calibration_cube.gcode --validate
./printeros samples/calibration_cube.gcode --stats
```

## Technologies

C++17, POSIX signals, pthreads, Bresenham interpolation, G-code, serial communication protocol, XOR checksums, real-time motor control simulation
