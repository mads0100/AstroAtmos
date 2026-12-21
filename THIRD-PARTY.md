# Third-party components

| Component | Revision used | License or notice |
|---|---|---|
| Espressif Arduino-ESP32 | 4.0.0 | Apache-2.0 project with component-specific notices. See [Espressif source](https://github.com/espressif/arduino-esp32/tree/4.0.0). |
| Adafruit BMP5xx | 1.0.3 | BSD-3-Clause, plus notices for bundled Bosch code. |
| Adafruit SHT4x | 1.0.5 | BSD-3-Clause. |
| Adafruit BusIO | 1.17.4 | MIT. |
| Adafruit Unified Sensor | 1.2.0 | Apache-2.0. |
| TinyGPSPlus | 1.0.3 | LGPL-2.1-or-later per its source headers. |
| 10Micron emulator | External test dependency | Apache-2.0. Obtain it separately. |

The repository contains AstroAtmos source and build instructions. The dependencies are installed separately through Arduino's package and library managers. Before redistributing an application binary, check the combined distribution requirements for the exact installed core and libraries, including TinyGPSPlus relinking and source requirements. Preserve the original component notices.
