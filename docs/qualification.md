# Qualification notes

## Observed on the prototype

- XIAO ESP32-C3 read the BMP581 and SHT45 together. The combined indoor sensor/UART soak exceeded 13 minutes.
- Local telemetry, password setup and change, Wi-Fi recovery and browser firmware upload worked on the device.
- The TCP emulator passed read-only polling, reconnect, weather write/readback, invalid and stale sample rejection, and independent sensor-disconnect recovery.
- The real GM1000HPS running firmware 3.4 reported parked and its site could be set through GPS site commissioning. Optional GPS elevation has no separate recorded verification.
- Parked weather writes received both acknowledgments and matched both readbacks after the controller stopped using the disconnected **On mount** weather source.
- GPS fix and hardware PPS operation were confirmed in a follow-up test on the assembled AstroAtmos unit.
- The outdoor timing diagnostic matched 372 labels with zero mismatches or skips. All 836 PPS edges since boot qualified. The last measured pulse width was 100.0 ms. One late RMC label matched an earlier edge.
- The latest assembled box fit with tape securing the boards. The GPS pocket would benefit from approximately 1–2 mm more clearance on the tight side.

## Pending

- Verify a weather update during steady tracking.
- Exercise the final optional relative clock correction against an emulator or in a controlled parked checkout. Earlier live offset measurements were within uncertainty. In one run the estimate was −26.8 ms ±33.3 ms, so a 1 ms adjustment could not be justified.
- Confirm GPS-only operation after an offline cold start if that capability is added.
- Qualify outdoor accuracy, enclosure durability and operation in deep cold. The prototype is intended for a sheltered placement.
- End-to-end rollback after a failing OTA boot, and clean-environment byte-for-byte build reproducibility, remain unqualified.

## Disconnected regression path

The [weather fixture](../tests/AstroAtmos-WeatherFixture.py) extends the [10Micron emulator](https://github.com/mads0100/10micron-emulator) locally. With Python 3.11 or later, run:

```sh
python tests/AstroAtmos-WeatherFixture.py /path/to/10micron-emulator --host 127.0.0.1 --port 10002
```

For a physical XIAO test, bind the fixture to the test PC's LAN address and point **Emulator weather test** at it. Check successful paired writes, known readbacks, offline recovery, and blocked writes when the sensor pair is invalid. The fixture models weather only. It does not qualify real mount behavior, site setters or clock correction.
