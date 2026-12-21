# AstroAtmos

AstroAtmos is a standalone ESP32-C3 weather and GPS accessory for 10Micron mounts. It reads local temperature and station pressure, can push refraction inputs over the mount's native TCP connection, and provides GPS site commissioning and timing diagnostics in a local browser. A PC is useful for the first USB flash. Normal operation runs on the device.

## Start here

- [Hardware and parts](hardware/BOM.md)
- [Wiring, printing and assembly](docs/assembly.md)
- [AstroAtmos.ino](firmware/AstroAtmos/AstroAtmos.ino) is the primary firmware sketch.
- [Firmware build, first flash and browser updates](docs/firmware.md)
- [Daily use, field networking and troubleshooting](docs/operation.md)
- [Qualification results and remaining checks](docs/qualification.md)
- [Licenses and third-party notices](LICENSE.md)

## Status

This is the first assembled prototype and a release candidate for the GM1000HPS. The live mount was tested for read-only access, a parked weather write and GPS site commissioning. GPS/PPS pairing, Wi-Fi recovery, browser firmware update and password change were demonstrated. The final application adds optional automatic parked clock correction. An actual clock correction and weather updates during tracking still need qualification. See the [qualification notes](docs/qualification.md) before enabling either feature.

AstroAtmos is an independent project. The mount computes refraction. AstroAtmos provides the inputs and does not issue slew, park or meridian-flip commands.
