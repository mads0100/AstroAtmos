# Assembly

## Print the enclosure

- [Base STL](../hardware/enclosure/AstroAtmos-Enclosure-Base.stl)
- [Lid STL](../hardware/enclosure/AstroAtmos-Enclosure-Lid.stl)
- [Editable OpenSCAD](../hardware/enclosure/AstroAtmos-Enclosure.scad)

Print both parts flat in the supplied orientations, at 100% scale and about 0.2 mm layer height. The lid prints roof-down. Check your slicer's preview at the roughly 28 mm USB opening and vent bridges. PETG is suitable for this sheltered installation. This printed case has vents and drains and has no ingress rating.

The enclosure uses one internal wall to separate the electronics from the temperature and pressure sensors. The sensor wires pass through the wall. Place the breadboard and XIAO at the USB opening, the GPS on the raised rails, and the two sensor boards on the adhesive pads in the vented bay. Leave the sensor ports and vents open. Dry-fit with USB plugged in and the GPS antenna lead and holder installed. The field-built enclosure needed roughly 1–2 mm extra clearance on one side of the GPS receiver. Double-sided tape secured the boards in the printed prototype. The included files are that tested enclosure revision.

## Wire the XIAO ESP32-C3

| XIAO pin | Connect to | Prototype color |
|---|---|---|
| `D4` / GPIO6 | SDA of both sensors | Red |
| `D5` / GPIO7 | SCL of both sensors | Orange |
| `D6` / GPIO21 (TX) | GPS RX | Blue |
| `D7` / GPIO20 (RX) | GPS TX | Green |
| `D3` / GPIO5 | GPS PPS | Purple |
| `3V3` | BMP581 VIN, SHT45 VIN/VCC, GPS VIN | Separate power lead |
| `GND` | All three board grounds | Common ground |

Wire with USB unplugged. The BMP581's `3Vo` is a regulator output. Power the breakout at `VIN`. The two I²C boards share the same SDA and SCL rows. Header wiring or a short STEMMA QT cable can provide the branch. Keep the GPS PPS and ground leads short and routed together. Seat the XIAO's Wi-Fi antenna on its U.FL connector. It is separate from the GPS antenna.

Power the assembled box in its intended location with the lid on. Check Wi-Fi, a GPS fix and about five qualified PPS pulses per five-second report. Give the sensor bay time to settle before enabling weather outputs.
