"""Emulate the mount clock for disconnected AstroAtmos qualification."""
import argparse
import re
import sys
import time
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("emulator", type=Path, help="Extracted emulator directory")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=10003)
    parser.add_argument("--offset-ms", type=int, default=-350,
                        help="Initial mount clock minus test PC UTC")
    parser.add_argument("--scenario", choices=("apply", "ignore", "drop", "tracking"),
                        default="apply")
    args = parser.parse_args()
    sys.path.insert(0, str(args.emulator.resolve()))

    from emulators.tenmicron import TenMicronModel, TenMicronServer

    class ClockModel(TenMicronModel):
        def __init__(self):
            super().__init__()
            self.offset_ms = args.offset_ms
            self.attempted = False
            self.state.status = 0 if args.scenario == "tracking" else 5

        def handle(self, command):
            with self.lock:
                if command == b":GJD2#":
                    if self.attempted and args.scenario == "drop":
                        return b"", True
                    jd = 2440587.5 + (time.time() + self.offset_ms / 1000) / 86400
                    return f"{jd:.8f}#".encode("ascii"), False
                if command.startswith(b":NUtim"):
                    match = re.fullmatch(rb":NUtim([+-][0-9]{3})#", command)
                    if not match or not 1 <= abs(int(match[1])) <= 250:
                        return b"0", False
                    self.attempted = True
                    if args.scenario == "apply":
                        self.offset_ms += int(match[1])
                    print(f"{command.decode('ascii')} mount offset now {self.offset_ms} ms",
                          flush=True)
                    return b"1", False
                return super().handle(command)

    server = TenMicronServer(ClockModel(), port=args.port, host=args.host)
    print(f"Clock fixture listening at {args.host}:{server.port}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.close()


if __name__ == "__main__":
    main()
