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

- During on-sky imaging with AstroAtmos active, the operator reported star eccentricity of 0.22–0.25, comparable to their previous MGPBox results on the same GM1000HPS. This records observed star shapes during those exposures.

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


## Disconnected clock correction

Use a separate bench AstroAtmos or keep the real mount isolated from the test device. Run the clock fixture on a PC whose UTC is synchronized.

```sh
python tests/AstroAtmos-ClockFixture.py /path/to/10micron-emulator --host 127.0.0.1 --port 10003
```

For an ESP32 test, bind to the test PC's LAN address and point AstroAtmos at that address and port. Select live mount mode with **weather outputs off**, the **parked clock correction** policy, a qualified time source, and a 100 ms threshold. The fixture defaults to a clock 350 ms slow and presents a parked GM1000HPS. Confirm five qualifying measurements lead to a positive correction of at most 250 ms and that a fresh read verifies improvement. Repeat with `--offset-ms 350` and expect a negative correction.

Restart the fixture for each scenario. With `--scenario tracking`, expect no clock setter. With `--scenario ignore`, expect a setter acknowledgment followed by a verification timeout and a hold. With `--scenario drop`, expect the same hold after readback becomes unavailable. Keep the fixture running beyond the 30-second timeout to verify there is no second setter. An offset over 2 seconds or a stale reference should also block writes. The fixture models the expected wire behavior. It does not establish physical controller behavior.
