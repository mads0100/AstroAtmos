# Licensing

- Original firmware and test fixture are licensed under [MIT](LICENSES/MIT.txt).
- Original enclosure design and print files are licensed under [CERN-OHL-P-2.0](LICENSES/CERN-OHL-P-2.0.txt).
- Original documentation is licensed under [CC BY 4.0](LICENSES/CC-BY-4.0.txt), attributed to the AstroAtmos contributors.

A locally built application binary includes compiled third-party components. Their original terms still apply. The build requires [Arduino-ESP32](https://github.com/espressif/arduino-esp32), [ESP-IDF](https://github.com/espressif/esp-idf), [Adafruit BMP5xx](https://github.com/adafruit/Adafruit_BMP5xx), [Adafruit SHT4x](https://github.com/adafruit/Adafruit_SHT4X), [Adafruit BusIO](https://github.com/adafruit/Adafruit_BusIO), [Adafruit Unified Sensor](https://github.com/adafruit/Adafruit_Sensor), and [TinyGPSPlus](https://github.com/mikalhart/TinyGPSPlus). See [THIRD-PARTY.md](THIRD-PARTY.md) for component notices and source versions.

The weather fixture imports the independent Apache-2.0 10Micron emulator at runtime. AstroAtmos implements its own firmware logic and uses MountWizzard4 and INDI as interoperability references.
