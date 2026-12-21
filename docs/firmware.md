# Firmware

## Build from source

Open [AstroAtmos.ino](../firmware/AstroAtmos/AstroAtmos.ino) in Arduino IDE. Use **XIAO_ESP32C3**, **USB CDC On Boot → Enabled**, and the **Default** partition scheme. The default layout has two OTA application slots. Select the USB COM port before uploading.

The first build used Arduino IDE 2.3.11 and these pinned inputs:

| Component | Version |
|---|---|
| ESP32 Arduino core by Espressif | 4.0.0 |
| Adafruit BMP5xx Library | 1.0.3 |
| Adafruit SHT4x Library | 1.0.5 |
| TinyGPSPlus | 1.0.3 |
| Adafruit BusIO | 1.17.4 |
| Adafruit Unified Sensor | 1.2.0 |

Install ESP32 through Boards Manager. If needed, add the [Espressif board index](https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json). Install the named libraries through Library Manager. For a CLI build with those dependencies already installed:

```sh
arduino-cli compile --fqbn esp32:esp32:XIAO_ESP32C3:CDCOnBoot=cdc --export-binaries firmware/AstroAtmos
```

These inputs document how to rebuild the application. Byte-for-byte reproduction in a second clean environment has not been verified.

## First USB flash and OTA

Use Arduino IDE **Upload** for a new or erased device. Arduino IDE **Sketch → Export Compiled Binary** creates the XIAO ESP32-C3 application image. Use `AstroAtmos.ino.bin` for the browser updater. The source release keeps dependency licenses and a rebuild recipe with the firmware.

For future updates, refresh **Settings**, choose **Firmware update**, and upload the application `.ino.bin`. Keep power connected until it reboots. Verify the dashboard returns, uptime starts over and saved settings persist. USB flashing remains the recovery path if the new application does not boot. Automatic rollback after boot failure has not been qualified.

Keep the dashboard and updater on a trusted local network. The interface uses HTTP. Do not forward it to the internet.
