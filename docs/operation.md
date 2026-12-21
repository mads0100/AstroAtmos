# Operation

## System health

The dashboard shows **Starting** while checks are gathering evidence during the first three minutes after boot. It shows **Good** as soon as all enabled checks pass. After the startup grace period it shows **Check clock** in yellow if the other checks pass and the clock measurement overlaps the tolerance boundary. An actual out-of-tolerance measurement, failed correction verification, or another unverified enabled check still shows **Fault**. Each row gives the reason. The headline is a diagnostic summary and does not control the mount.

The mount site comparison uses read-only queries about once a minute and requests ultra-precision on its own connection. It shows the horizontal separation and, when available, GPS minus mount elevation. The horizontal check allows 25 m plus the rounding implied by the controller's coordinate format. A separation above 25 m that passes because of this allowance is labeled **Within mount coordinate precision**. Site changes still require manual commissioning.

The clock row is active during timing diagnostics or automatic parked correction. A clock reading is within tolerance when its full uncertainty interval fits inside the selected tolerance. A working GPS pulse or qualified NTP reference is shown separately from the mount clock result.


## Join Wi-Fi

On an unconfigured unit, join the device-specific **AstroAtmos-Setup-…** network with password `astroatmos`. Open [the setup page](http://192.168.4.1/wifi), sign in with **admin / astroatmos**, enter a 2.4 GHz Wi-Fi network and choose an admin password of at least 12 characters. The setup hotspot closes once the device joins or after five minutes. Find the assigned address in the router's client list or in the USB serial output at 115200 baud.

Change networks from the dashboard's **Wi-Fi** page. The old credentials are kept until the candidate network assigns an IP address. When the saved network is unreachable, a recovery hotspot opens after about a minute. Join it with the setup hotspot password and use your existing admin login to change Wi-Fi. Mount writes and firmware upload are unavailable through the setup hotspot. On a field network, you can connect the mount's Ethernet port to a travel router and join its 2.4 GHz network from AstroAtmos. GPS reception and refraction updates can run with no internet service. The initial PPS-to-UTC association currently uses an accessible NTP server.

## Mount modes

Enter the controller's IPv4 address and native TCP port in **Settings**. Typical native ports are `3490` and `3492`. Use the same controller address and port configured in your mount client.

| Mode | Behavior |
|---|---|
| Sensors only | Local weather and GPS, no mount query |
| Mount read-only | Display mount status and stored refraction inputs |
| Emulator weather test | Weather writes to the identified test fixture on port 10002 |
| Push to mount | Apply enabled weather and clock policies in **Mount outputs** |
| Site commissioning | Preview and explicitly apply a GPS site on a parked GM1000HPS |

The live write checks in this revision target the GM1000HPS product identity. Other controllers have not been qualified.

## Weather

Enable refraction correction on the mount. If a disconnected serial weather accessory is still the active **On mount** source, change that source selection before attempting AstroAtmos weather pushes. The controller can acknowledge a TCP setter while continuing to report values from the selected accessory. In MW4, use **Manual** refraction updates and leave **On mount** unselected when AstroAtmos owns the automatic weather writes.

In **Mount outputs**, choose temperature, pressure, both or off. The firmware evaluates fresh inputs once a second with a 60-sample moving average. It writes if the enabled temperature changes by more than 0.1 °C or the enabled pressure by more than 5 hPa from the last verified update. It permits steady tracking and parked states and defers during slews or transitions. Both enabled fields are sent together, pressure first, and compared with mount readback. Pressure is **local station pressure in hPa**. Humidity stays on the dashboard.

## Site and time

In **Site commissioning → Site setup**, wait for two minutes of qualifying GPS fixes. Compare the GPS proposal with the saved mount site. Commissioning requires latitude and longitude readback to 0.1 arcsecond before sending either coordinate. It verifies each write at that same precision. With the mount parked, confirm the preview and click **Apply GPS site once**. Choose GPS elevation only if you want it to replace the mount's existing elevation. Leave automatic site pushes in other clients off when commissioning through AstroAtmos.

Clock correction defaults to **Compare only**. Start **GPS / PPS timing** from Settings to open the timing and mount-offset diagnostics. **Mount outputs** offers NTP, GPS/PPS or Auto and a 1–1000 ms correction threshold. **Correct when parked** requires **Push to mount**, a qualified source, and repeated measurements beyond the threshold and their uncertainty. Corrections are relative, capped at 250 ms, and held if subsequent readback cannot verify improvement. The 100 ms default is a prototype setting. No automatic absolute clock set is implemented. GPS/PPS currently needs NTP to label the first UTC second after boot. Compare-only is appropriate when MW4 or another client owns the mount clock.

## Troubleshooting

| Symptom | Check |
|---|---|
| Mount is stale | Confirm the native TCP port, network reachability and controller power. |
| Setters acknowledge but old weather values remain | Check the active mount weather source and whether MW4 or another client is feeding refraction data. |
| GPS has fix but PPS looks noisy | Compare the raw and qualified counts. The known-good receiver produced 100 ms pulses and about five edges per five-second report. |
| Site Apply button is absent | Check the stable window and last blocker. Site mode requires fresh, stable 3D fixes and readable mount site values. |
| Browser update says to open Settings | Refresh Settings, reauthenticate if needed, then choose the application binary again. |
| No monitor output | Check the COM port and enable USB CDC On Boot. |
