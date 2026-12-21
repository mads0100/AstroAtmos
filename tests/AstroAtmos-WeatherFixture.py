"""Opt-in weather-write fixture for the public 10Micron emulator."""
import argparse
import re
import sys
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("emulator", type=Path, help="Extracted emulator directory")
parser.add_argument("--host", default="127.0.0.1")
parser.add_argument("--port", type=int, default=10002)
args = parser.parse_args()
sys.path.insert(0, str(args.emulator.resolve()))

from emulators.tenmicron import TenMicronModel, TenMicronServer


class WeatherWriteModel(TenMicronModel):
    def handle(self, command):
        setters = {
            b":SRTMP": (rb"[+-][0-9]{3}\.[0-9]", "temperature_c", -60, 60),
            b":SRPRS": (rb"[0-9]{4}\.[0-9]", "pressure_hpa", 300, 1100),
        }
        for prefix, (pattern, field, low, high) in setters.items():
            if command.startswith(prefix):
                payload = command[len(prefix):-1]
                if not command.endswith(b"#") or not re.fullmatch(pattern, payload):
                    return b"0", False
                value = float(payload)
                if not low <= value <= high:
                    return b"0", False
                with self.lock:
                    setattr(self.state, field, value)
                print(f"Accepted {command.decode('ascii')}", flush=True)
                return b"1", False
        return super().handle(command)


model = WeatherWriteModel()
model.state.product = "AstroAtmos weather fixture"
server = TenMicronServer(model, port=args.port, host=args.host)
print(f"AstroAtmos weather fixture listening at {args.host}:{server.port}", flush=True)
try:
    server.serve_forever()
except KeyboardInterrupt:
    pass
finally:
    server.close()

