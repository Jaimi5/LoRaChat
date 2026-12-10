#!/usr/bin/env python3
"""Provisioning station: flashes and checks every node that is plugged in, several at once.

    python floor_station.py [--role sensor|gateway] [--key-file deploy.key]
        [--inventory nodes.csv] [--no-check] [--watch]

Asks once for the name and the password of the maintenance WiFi (the phone hotspot), then
watches the USB ports. Each new board is recognised by its USB chip (ESP32-S3 port: T3-S3,
USB-serial bridge: T-Beam) and gets the floor release of its board with flash_floor: flash, key,
WiFi, role, and with the check a mesh neighbour and a signed report accepted by the OTA server,
which is what makes the node appear on the web. The battery reading is printed at the end.

A board that passed is not touched again when it is replugged; a board that failed is tried once
more. --watch only lists what is plugged in and flashes nothing. Stop with Ctrl+C.
Run with Windows Python (pyserial, esptool from PlatformIO).
"""
import argparse
import getpass
import re
import sys
import threading
import time
from pathlib import Path
from typing import Dict, List, Optional, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parent))

import ap_pass  # noqa: E402
import flash_floor  # noqa: E402

REPO = Path(__file__).resolve().parents[2]
ESPRESSIF_VID = 0x303A
# USB-serial bridges of the T-Beam revisions: CH9102/CH340 and CP210x.
BRIDGE_VIDS = {0x1A86, 0x10C4}
WIFI_TEXT_MAX = 37
MAX_ATTEMPTS = 2
POLL_S = 1.0
WEB_NODE_URL = "https://loramesher.com/ota/nodes/"


def board_of(vid: Optional[int]) -> Optional[str]:
    """@return the release env for the USB vendor of a port, or None for a foreign device."""
    if vid == ESPRESSIF_VID:
        return "t3s3"
    if vid in BRIDGE_VIDS:
        return "tbeam"
    return None


def check_wifi_text(ssid: str, password: str) -> Optional[str]:
    """@return what is wrong with the credentials, or None."""
    if not ssid or not password:
        return "name and password are both needed"
    if " " in ssid or " " in password:
        return "no spaces: the node reads name and password as two words"
    if len(password) < 8:
        return "a WPA2 password has 8 characters or more"
    if len(ssid) + len(password) > WIFI_TEXT_MAX:
        return f"name plus password is {len(ssid) + len(password)} characters, the limit is " \
               f"{WIFI_TEXT_MAX}"
    return None


def parse_battery(reply: str) -> str:
    match = re.search(r"(\d+)mV\s+(\d+)%", reply)
    return f"{match.group(1)} mV ({match.group(2)} %)" if match else reply


def list_ports() -> Dict[str, Tuple[Optional[int], str, str]]:
    """@return port name -> (USB vendor, identity of the board, description)."""
    from serial.tools import list_ports as tools
    return {p.device: (p.vid, p.serial_number or p.device, p.description or "")
            for p in tools.comports()}


class Station:
    def __init__(self, args, key: bytes, wifi: Optional[Tuple[str, str]]):
        self.args = args
        self.key = key
        self.wifi = wifi
        self.lock = threading.Lock()
        self.active: Dict[str, threading.Thread] = {}
        self.attempts: Dict[str, int] = {}
        self.passed: Dict[str, str] = {}
        self.rows: List[Dict[str, str]] = []

    def say(self, text: str) -> None:
        with self.lock:
            print(f"{time.strftime('%H:%M:%S')}  {text}", flush=True)

    def images_for(self, board: str) -> flash_floor.ReleaseImages:
        images = flash_floor.ReleaseImages.from_folder(self.release_of(board))
        images.check()
        return images

    def release_of(self, board: str) -> Path:
        return self.args.release_root / board / self.args.version

    def on_arrival(self, port: str, vid: Optional[int], identity: str, description: str) -> None:
        if port.upper() in self.args.ignore:
            self.say(f"{port}: left alone (--ignore)")
            return
        board = board_of(vid)
        if board is not None and self.args.board:
            board = self.args.board
        if board is None:
            self.say(f"{port}: not a node ({description}), ignored")
            return
        if self.args.watch:
            self.say(f"{port}: {board} connected ({description})")
            return
        if identity in self.passed:
            self.say(f"{port}: node {self.passed[identity]} already passed, nothing to do")
            return
        if self.attempts.get(identity, 0) >= MAX_ATTEMPTS:
            self.say(f"{port}: failed {MAX_ATTEMPTS} times, set it aside")
            return
        self.attempts[identity] = self.attempts.get(identity, 0) + 1
        task = "Storing the WiFi" if self.args.wifi_only else f"Flashing {self.args.version}"
        self.say(f"{port}: {board} connected, cable and power OK. {task}")
        thread = threading.Thread(target=self.work, args=(port, board, identity), daemon=True)
        self.active[port] = thread
        thread.start()

    def work(self, port: str, board: str, identity: str) -> None:
        row: Dict[str, str] = {"port": port}
        try:
            if self.args.wifi_only:
                row.update(self.change_wifi(port))
                raise StopIteration
            images = self.images_for(board)
            # A node with an erased NVS is a sensor already; only a gateway needs the command.
            role = self.args.role if self.args.role == "gateway" else None
            run = argparse.Namespace(
                esptool=self.args.esptool, keep_nvs=False, release=self.release_of(board),
                role=role, check=not self.args.no_check,
                ota_server=f"{self.args.ota_base}/{board}/",
                mesh_timeout=self.args.mesh_timeout, wifi_timeout=self.args.wifi_timeout)
            row = flash_floor.run_board(port, run, images, self.key, self.wifi, self.say)
            row["role"] = self.args.role
            row["battery"] = self.read_battery(port)
        except StopIteration:
            pass
        except (flash_floor.FloorError, OSError) as error:
            row.update(result="ERROR", checks=str(error).splitlines()[0])
        with self.lock:
            if "node" in row and not self.args.wifi_only:
                flash_floor.append_inventory(self.args.inventory, row)
            self.rows.append(row)
        result = row.get("result") or "DONE"
        good = result in ("PASS", "DONE")
        if good:
            self.passed[identity] = row.get("node", "?")
        lines = [f"{port}: ===== {result} node {row.get('node', '?')} ({board}) ====="]
        if row.get("checks"):
            lines.append(f"{port}:   {row['checks']}")
        if row.get("battery"):
            lines.append(f"{port}:   battery {row['battery']} (reads high while on USB)")
        if result == "PASS":
            lines.append(f"{port}:   on the web: {WEB_NODE_URL}{row['node']}")
            lines.append(f"{port}:   it blinks now. Write {row['node']} on its label, then "
                         f"unplug it")
        elif not good:
            lines.append(f"{port}:   unplug it and plug it again for one more try")
        self.say("\n          ".join(lines))

    def change_wifi(self, port: str) -> Dict[str, str]:
        """Stores the maintenance WiFi on a node that is already provisioned, without flashing,
        and with the check opens a pull window on it."""
        serial_port = flash_floor.SerialPort(port)
        try:
            version = flash_floor.command(serial_port, "/version")
            row = {"node": f"{flash_floor.parse_node(version):04X}", "ver": version.split(" ")[0]}
            reply = flash_floor.command(serial_port,
                                        f"/maint.wifi {self.wifi[0]} {self.wifi[1]}")
            if "stored" not in reply:
                raise flash_floor.FloorError(f"/maint.wifi failed: {reply}")
            if not self.args.no_check:
                wifi = flash_floor.check_server(serial_port, None, self.args.wifi_timeout)
                row["checks"] = f"wifi={wifi}"
                row["result"] = "PASS" if wifi == "ok" else "FAIL"
            return row
        finally:
            serial_port.close()

    def read_battery(self, port: str) -> str:
        try:
            serial_port = flash_floor.SerialPort(port)
            try:
                return parse_battery(flash_floor.command(serial_port, "/power"))
            finally:
                serial_port.close()
        except (flash_floor.FloorError, OSError):
            return ""

    def run(self) -> None:
        seen: Dict[str, Tuple[Optional[int], str, str]] = {}
        while True:
            now = list_ports()
            for port in [name for name, thread in self.active.items() if not thread.is_alive()]:
                del self.active[port]
            for port, (vid, identity, description) in now.items():
                # A board restarts its USB port while it is flashed: not a new arrival.
                if port not in seen and port not in self.active:
                    self.on_arrival(port, vid, identity, description)
            for port in seen:
                if port not in now and port not in self.active:
                    self.say(f"{port}: unplugged")
            seen = now
            time.sleep(POLL_S)

    def summary(self) -> str:
        done = [row for row in self.rows if "node" in row]
        passed = [row for row in done if row.get("result") in ("PASS", "", None)]
        text = flash_floor.format_table(self.rows) if self.rows else "No node was processed."
        return f"{text}\n{len(passed)} of {len(self.rows)} OK. Inventory: {self.args.inventory}"


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--version", default=(REPO / "version.txt").read_text().strip(),
                        help="release to flash (default: version.txt)")
    parser.add_argument("--release-root", type=Path, default=REPO / "release")
    parser.add_argument("--key-file", type=Path, default=REPO / "release/bench/deploy_bench.key")
    parser.add_argument("--role", choices=["sensor", "gateway"], default="sensor")
    parser.add_argument("--inventory", type=Path, default=REPO / "release/nodes_argencola.csv")
    parser.add_argument("--esptool", type=Path, default=flash_floor.default_esptool())
    parser.add_argument("--ota-base", default="http://loramesher.com/fw")
    parser.add_argument("--no-check", action="store_true",
                        help="flash and provision only: no mesh and no server check")
    parser.add_argument("--mesh-timeout", type=float, default=180.0)
    parser.add_argument("--wifi-timeout", type=float, default=90.0)
    parser.add_argument("--board", choices=["tbeam", "t3s3", "lora32"],
                        help="flash this release on every node (a LoRa32 looks like a T-Beam "
                             "on USB, so it must be named)")
    parser.add_argument("--wifi-file", type=Path,
                        help="read the hotspot from this file (name, then password, one per "
                             "line) and ask nothing")
    parser.add_argument("--ignore", default="", type=lambda text: {
                            name.strip().upper() for name in text.split(",") if name.strip()},
                        help="ports to leave alone, separated by commas")
    parser.add_argument("--wifi-only", action="store_true",
                        help="no flashing: store a new maintenance WiFi on provisioned nodes")
    parser.add_argument("--watch", action="store_true",
                        help="only report what is plugged in, flash nothing")
    args = parser.parse_args(argv)

    key = b""
    wifi = None
    if not args.watch:
        try:
            key = ap_pass.load_key(args.key_file)
            for board in ([args.board] if args.board else ["t3s3", "tbeam"]):
                folder = args.release_root / board / args.version
                if not (folder / "firmware.bin").is_file():
                    raise flash_floor.FloorError(f"{folder} has no firmware.bin")
        except (flash_floor.FloorError, ap_pass.KeyFileError, OSError) as error:
            print(f"Error: {error}", file=sys.stderr)
            return 1
        print(f"Release {args.version}, role {args.role}, deployment key "
              f"{ap_pass.key_fingerprint(key)}")
        while wifi is None:
            if args.wifi_file:
                try:
                    ssid, password = flash_floor.read_wifi_file(args.wifi_file)
                except (flash_floor.FloorError, OSError) as error:
                    print(f"Error: {error}", file=sys.stderr)
                    return 1
            else:
                ssid = input("Hotspot name (2.4 GHz, WPA2): ").strip()
                password = getpass.getpass("Hotspot password (not shown): ")
            problem = check_wifi_text(ssid, password)
            if problem and args.wifi_file:
                print(f"Error: {args.wifi_file}: {problem}", file=sys.stderr)
                return 1
            if problem:
                print(f"  {problem}")
            else:
                wifi = (ssid, password)
        if not args.no_check:
            print("The check needs the gateway running and the hotspot on, next to the bench.")
    print("Plug the nodes in, antenna first. Ctrl+C ends.\n", flush=True)

    station = Station(args, key, wifi)
    try:
        station.run()
    except KeyboardInterrupt:
        pass
    if station.active:
        print("Waiting for the nodes still in progress (Ctrl+C again to leave them)...")
        try:
            for thread in list(station.active.values()):
                thread.join()
        except KeyboardInterrupt:
            pass
    if not args.watch:
        print(station.summary())
    return 0


if __name__ == "__main__":
    sys.exit(main())
