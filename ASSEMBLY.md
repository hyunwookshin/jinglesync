# Hardware Assembly Instructions

[Back to README](README.md)

This guide describes how to connect the ESP32, INMP441 microphone, MOSFET switch, and 12V Christmas string lights.

These instructions assume basic familiarity with electronic components and DC wiring. Refer to the project README for the hardware list and software details.

## 1. Connect the INMP441 Microphone

Connect the INMP441 I²S microphone to the ESP32 DevKitC using the following pin mapping:

| INMP441 | ESP32 |
|---|---|
| VDD | 3V3 |
| GND | GND |
| SCK | GPIO26 |
| WS | GPIO25 |
| SD | GPIO33 |
| L/R | GND |

![First Connect](images/first_connect.jpg)

The microphone operates at 3.3V. Do not connect its VDD pin to 5V.

## 2. Connect the MOSFET Module

The MOSFET module controls power to the Christmas lights using a signal from the ESP32.

Connect the control side of the MOSFET module:

| MOSFET Control | Connection |
|---|---|
| Signal / IN | ESP32 GPIO27 |
| Control GND | ESP32 GND |

If your module requires a separate control-side power input, connect it according to the module's specifications. Verify that its control input is compatible with the ESP32's 3.3V logic.

The ESP32 and MOSFET switching circuit must share a common ground reference.

![Second Connect](images/second_connect.jpg)

## 3. Connect the Christmas Lights

The Christmas lights use a separate 12V DC power supply.

1. Confirm that the lights are rated for 12V DC and determine their polarity.
2. Connect the lights and the 12V adapter through the MOSFET module's switching terminals, following the module's documented wiring configuration.
3. Install an appropriately rated inline fuse on the positive supply line.
4. Verify that the MOSFET module supports the lights' operating current.

**Important:** The exact load-side connections depend on the MOSFET module's terminal layout. Do not assume that terminals labeled `VCC`, `OUT`, `+`, or `−` have identical functions across different modules.

Do not connect the 12V supply directly to any ESP32 GPIO pin.

## 4. Connect the Power Supplies

JingleSync uses two power sources:

| Power Source | Component |
|---|---|
| USB 5V | ESP32 DevKitC |
| 12V DC adapter | Christmas lights |

![Power cords](images/power_cords.jpg)

The microphone receives 3.3V from the ESP32.

The MOSFET controls the 12V lighting circuit while receiving its switching signal from GPIO27.

Ensure the required common ground connections are established according to the MOSFET module's specifications.

## 5. Upload the Firmware

The project uses PlatformIO with the Arduino framework.

1. Open the JingleSync project in PlatformIO.
2. Connect the ESP32 to your computer using USB.
3. Select the appropriate ESP32 board and serial port.
4. Build and upload the firmware.

The ESP32 should be programmed before connecting power to the lighting circuit.

## 6. Test the Assembly

![circuit](images/final_assembly.jpg)

Before applying power, verify the wiring, polarity, insulation, and absence of short circuits.

1. Power the ESP32 through USB.
2. Confirm that the firmware starts correctly.
3. Connect the 12V lighting supply.
4. Verify that the lights operate in their default flashing mode.
5. Play music near the microphone.
6. Observe whether the lights begin following the detected rhythm.

JingleSync may take several seconds to estimate a stable tempo. Synchronization is approximate and can vary depending on the music and surrounding noise.

## Safety Notes

- Use only compatible low-voltage DC Christmas lights.
- Never connect 12V directly to ESP32 GPIO pins.
- Verify the MOSFET module's terminal layout before connecting power.
- Use appropriate overcurrent protection and secure, insulated connections.
- Disconnect both power supplies before modifying the wiring.
- Do not leave an exposed prototype operating unattended.
- Use a suitable enclosure and complete electrical safety checks before considering permanent installation.

This is an experimental hobby project. The instructions describe the general assembly process and are not a substitute for the component manufacturers' electrical specifications. Please check
the disclaimer section in README.md.

Users are responsible for verifying component compatibility, electrical safety, and proper installation before operating the hardware.