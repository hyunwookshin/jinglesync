# JingleSync

**Music-reactive Christmas lights powered by an ESP32.**

![circuit](images/circuit_diagram.png)

A small holiday hardware project that makes ordinary 12V Christmas string lights dance along to music playing in the room.

JingleSync uses an ESP32, an I²S microphone, and a MOSFET switch to control the lights. It analyzes incoming audio using a Fast Fourier Transform (FFT), detects changes in the frequency spectrum, and estimates the musical beat.

Note: This is a hands-on electronics project requiring physical assembly, wiring, and potentially soldering. Uploading the firmware to an ESP32 alone is not sufficient to reproduce the setup.

## Demo

[Youtube Short](https://www.youtube.com/shorts/qX4v8IjyqSM)

## How It Works

```text
Ambient Music
     ↓
INMP441 Microphone
     ↓
ESP32
     ├── FFT + Spectral Flux
     ├── Onset Detection
     └── Tempo Estimation & Beat Tracking
     ↓
GPIO27
     ↓
MOSFET Switch
     ↓
12V Christmas Lights
```

JingleSync listens to ambient audio and analyzes changes in the frequency spectrum to identify musical onsets.

It estimates tempo from recent onset patterns and attempts to synchronize the lights with the musical beat.

The lights operate in three modes:

- **Idle:** Slow, regular flashing when no music is detected.
- **Searching:** Flashes on detected musical onsets while estimating tempo.
- **Synchronized:** Flashes on predicted beats once a stable tempo is established.

## Hardware

See [ASSEMBLY](ASSEMBLY.md)

| Component | Purpose |
|---|---|
| ESP32 DevKitC | Main microcontroller |
| INMP441 I²S microphone | Ambient audio capture |
| AOD4184 MOSFET module | Switches the 12V lighting circuit |
| 12V Christmas string lights | Lighting output |
| 12V DC power adapter | Supplies the lights |
| USB 5V supply | Powers the ESP32 |
| Wires and connectors | Electrical connections |

## Pin Configuration

| INMP441 | ESP32 |
|---|---|
| VDD | 3V3 |
| GND | GND |
| SCK | GPIO26 |
| WS | GPIO25 |
| SD | GPIO33 |
| L/R | GND |

MOSFET control: ESP32 GPIO27 (digital switching signal).

The ESP32 and 12V lighting circuit use separate power supplies, with a common ground reference for MOSFET control. Verify the module's switching configuration and the polarity of the lighting circuit before connecting power.

Do not connect 12V directly to the ESP32 GPIO pins.

## Software

Developed using PlatformIO with the Arduino framework.

The audio-processing pipeline uses:

- 16 kHz audio sampling
- 512-point FFT
- Spectral-flux onset detection
- Eight-second onset history
- Tempo search between 70 and 180 BPM
- Evidence-based tempo acquisition
- Beat prediction and tempo tracking

The lighting operates in two mode:
Uniform: Flashes uniformly to indicate neutral state with no music, or when there is no confidence in the musical beats.
Synchronized: Flashes on predicted beats when the algorithm has sufficient confidence in the estimated tempo.

## Limitations

This is an experimental prototype.

Beat synchronization is approximate and may miss beats or lose synchronization, particularly with complex music or background noise.

The prototype has been demonstrated in supervised operation. Before permanent or unattended use, the electrical assembly requires appropriate overcurrent protection, secure connections, and an enclosure.

### Disclaimer

This project is provided as-is for educational and hobby purposes. Review the circuit design, component specifications, and relevant safety precautions before building or modifying the hardware

This project is provided without warranties of any kind. The authors and contributors assume no responsibility for damages, injuries, or losses arising from the assembly, modification, or use of this project, to the extent permitted by applicable law.

Users are responsible for verifying component compatibility, electrical safety, and proper installation before operating the hardware.