#!/usr/bin/env python3
"""
Bitaxe autotune (AxeOS / ESP-Miner) over the REST API.

Steps through frequency/core-voltage combinations, measures hashrate, ASIC
error rate, temperatures and power draw, and finally proposes profiles
(max hashrate / max efficiency). The firmware is not modified: only
PATCH /api/system is used, which ESP-Miner applies live
(see power_management_task.c).

Safety:
  - Hard limits on ASIC temperature, voltage-regulator (VR) temperature and
    power draw, checked on every sample. If any is exceeded, the test stops
    climbing and the previous safe point is kept.
  - Frequency/voltage range is bounded by the script itself (the firmware
    does not validate it).
  - Original settings are restored if the script exits without applying a
    profile (Ctrl+C, error, lost connection, etc.).

Usage:
  python bitaxe_autotune.py --host 192.168.1.65            # 68 °C, 25 W by default
  python bitaxe_autotune.py --host 192.168.1.65 --dry-run  # read state and show the plan only
  python bitaxe_autotune.py --quick                        # shorter measurements (less reliable)
  python bitaxe_autotune.py --apply max|eff|original       # pick a profile without prompting

The host can also be set with the BITAXE_HOST environment variable.
"""

import argparse
import csv
import json
import os
import signal
import sys
import time
import urllib.error
import urllib.request
from dataclasses import dataclass, field
from datetime import datetime

# ---------------------------------------------------------------------------
# Hard limits (independent of command-line arguments)
# ---------------------------------------------------------------------------
HARD_MIN_FREQ = 400
HARD_MAX_FREQ = 700
HARD_MIN_MV = 1000
HARD_MAX_MV = 1250  # highest value AxeOS itself offers for the BM1370

DEFAULT_FREQS = [490, 525, 550, 575, 600, 625, 650]
VOLTAGE_STEP = 25


@dataclass
class Result:
    freq: int
    mv: int
    hashrate: float = 0.0        # GH/s, sample average
    error_pct: float = 0.0       # ASIC error %, average
    temp: float = 0.0            # ASIC °C, maximum
    vr_temp: float = 0.0         # VR °C, maximum
    power: float = 0.0           # W, average
    power_max: float = 0.0       # W, maximum
    fan_pct: float = 0.0         # %, average
    samples: int = 0
    status: str = "ok"           # ok | limit:<reason>
    notes: list = field(default_factory=list)

    @property
    def valid_hashrate(self) -> float:
        """Estimated useful hashrate, discounting the ASIC error rate."""
        return self.hashrate * (1 - self.error_pct / 100.0)

    @property
    def j_per_th(self) -> float:
        th = self.valid_hashrate / 1000.0
        return self.power / th if th > 0 else float("inf")


class AbortTune(Exception):
    """Serious condition: stop everything and restore the original settings."""


class Bitaxe:
    def __init__(self, host: str, timeout: float = 8.0):
        self.base = f"http://{host}"
        self.timeout = timeout

    def _request(self, method: str, path: str, body=None):
        data = json.dumps(body).encode() if body is not None else None
        req = urllib.request.Request(self.base + path, data=data, method=method)
        if data is not None:
            req.add_header("Content-Type", "application/json")
        with urllib.request.urlopen(req, timeout=self.timeout) as resp:
            raw = resp.read()
            return json.loads(raw) if raw else None

    def info(self, retries: int = 6) -> dict:
        last = None
        for _ in range(retries):
            try:
                return self._request("GET", "/api/system/info")
            except (urllib.error.URLError, TimeoutError, ConnectionError, json.JSONDecodeError) as e:
                last = e
                time.sleep(5)
        raise AbortTune(f"Bitaxe not responding: {last}")

    def asic(self) -> dict:
        return self._request("GET", "/api/system/asic")

    def set_point(self, freq: int, mv: int):
        if not (HARD_MIN_FREQ <= freq <= HARD_MAX_FREQ and HARD_MIN_MV <= mv <= HARD_MAX_MV):
            raise AbortTune(f"Operating point outside hard limits: {freq} MHz / {mv} mV")
        for _ in range(4):
            try:
                self._request("PATCH", "/api/system", {"frequency": freq, "coreVoltage": mv})
                return
            except urllib.error.HTTPError as e:
                if e.code in (401, 403):
                    raise AbortTune(f"The API rejected the change (HTTP {e.code}). Is a password set?")
                time.sleep(3)
            except (urllib.error.URLError, TimeoutError, ConnectionError):
                time.sleep(3)
        raise AbortTune(f"Could not apply {freq} MHz / {mv} mV")


def log(msg: str):
    print(f"[{datetime.now():%H:%M:%S}] {msg}", flush=True)


def check_health(d: dict):
    if d.get("overheat_mode"):
        raise AbortTune("The Bitaxe entered overheat mode.")
    if d.get("miningPaused"):
        raise AbortTune("Mining was paused.")


def limit_violation(d: dict, args) -> str | None:
    temp = d.get("temp", -1)
    vr = d.get("vrTemp", -1)
    power = d.get("power", 0)
    if temp is None or temp <= 0:
        return "invalid ASIC temperature reading"
    if temp > args.max_temp:
        return f"ASIC {temp:.1f} °C > {args.max_temp} °C"
    if vr is not None and vr > args.max_vr_temp:
        return f"VR {vr:.1f} °C > {args.max_vr_temp} °C"
    if power > args.max_power:
        return f"power {power:.1f} W > {args.max_power} W"
    return None


def run_point(bx: Bitaxe, freq: int, mv: int, args, writer) -> Result:
    r = Result(freq, mv)
    log(f"→ Testing {freq} MHz / {mv} mV (settle {args.settle}s, measure {args.measure}s)")
    bx.set_point(freq, mv)

    # Settling phase: limits are watched here too
    t_end = time.time() + args.settle
    while time.time() < t_end:
        time.sleep(args.interval)
        d = bx.info()
        check_health(d)
        v = limit_violation(d, args)
        if v:
            r.status = f"limit:{v}"
            log(f"  ✗ Limit hit while settling: {v}")
            return r

    # Measurement phase
    hr, err, pw, fan = [], [], [], []
    t_end = time.time() + args.measure
    while time.time() < t_end:
        time.sleep(args.interval)
        d = bx.info()
        check_health(d)
        v = limit_violation(d, args)
        writer.writerow([datetime.now().isoformat(timespec="seconds"), freq, mv,
                         d.get("hashRate"), d.get("errorPercentage"), d.get("temp"),
                         d.get("vrTemp"), d.get("power"), d.get("fanspeed"),
                         d.get("coreVoltageActual"), d.get("actualFrequency")])
        if v:
            r.status = f"limit:{v}"
            log(f"  ✗ Limit hit while measuring: {v}")
            break
        hr.append(d.get("hashRate", 0.0))
        err.append(d.get("errorPercentage", 0.0))
        pw.append(d.get("power", 0.0))
        fan.append(d.get("fanspeed", 0.0))
        r.temp = max(r.temp, d.get("temp", 0.0))
        r.vr_temp = max(r.vr_temp, d.get("vrTemp", 0.0) or 0.0)
        r.power_max = max(r.power_max, d.get("power", 0.0))

    if hr:
        # Drop the first quarter of samples: firmware averages are still converging
        k = len(hr) // 4
        hr, err, pw, fan = hr[k:], err[k:], pw[k:], fan[k:]
        r.samples = len(hr)
        r.hashrate = sum(hr) / len(hr)
        r.error_pct = sum(err) / len(err)
        r.power = sum(pw) / len(pw)
        r.fan_pct = sum(fan) / len(fan)

    if r.status == "ok":
        log(f"  ✓ {r.hashrate:7.1f} GH/s | error {r.error_pct:5.2f}% | valid {r.valid_hashrate:7.1f} GH/s | "
            f"{r.power:5.1f} W | {r.j_per_th:5.2f} J/TH | ASIC {r.temp:.1f} °C | VR {r.vr_temp:.1f} °C | fan {r.fan_pct:.0f}%")
    return r


def print_table(results):
    print()
    print(f"{'MHz':>5} {'mV':>5} {'GH/s':>8} {'err%':>6} {'valid':>8} {'W':>6} {'J/TH':>6} {'ASIC':>6} {'VR':>5} {'fan':>4}  status")
    for r in results:
        print(f"{r.freq:>5} {r.mv:>5} {r.hashrate:>8.1f} {r.error_pct:>6.2f} {r.valid_hashrate:>8.1f} "
              f"{r.power:>6.1f} {r.j_per_th:>6.2f} {r.temp:>6.1f} {r.vr_temp:>5.1f} {r.fan_pct:>4.0f}  {r.status}")
    print()


def main():
    p = argparse.ArgumentParser(description="Frequency/voltage autotune for the Bitaxe")
    p.add_argument("--host", default=os.environ.get("BITAXE_HOST"),
                   help="Bitaxe IP or hostname (or set BITAXE_HOST)")
    p.add_argument("--max-temp", type=float, default=68.0, help="Max ASIC temperature (°C)")
    p.add_argument("--max-vr-temp", type=float, default=80.0, help="Max voltage-regulator temperature (°C)")
    p.add_argument("--max-power", type=float, default=25.0, help="Max power draw (W)")
    p.add_argument("--error-target", type=float, default=3.0,
                   help="ASIC error rate (%%) considered good; above it, more voltage is tried")
    p.add_argument("--freqs", default=",".join(map(str, DEFAULT_FREQS)),
                   help="Comma-separated frequencies to test (MHz)")
    p.add_argument("--start-mv", type=int, default=1100, help="Starting core voltage for the first frequency (mV)")
    p.add_argument("--settle", type=int, default=90, help="Settling time per point (s)")
    p.add_argument("--measure", type=int, default=240, help="Measurement time per point (s)")
    p.add_argument("--interval", type=int, default=10, help="Seconds between samples")
    p.add_argument("--quick", action="store_true", help="Settle 60 s and measure 120 s per point")
    p.add_argument("--apply", choices=["max", "eff", "original"], help="Profile to apply at the end, without prompting")
    p.add_argument("--dry-run", action="store_true", help="Only show current state and the plan")
    args = p.parse_args()

    if not args.host:
        p.error("--host is required (or set the BITAXE_HOST environment variable)")

    # The Windows console may not be UTF-8 (°, →, ✓)
    try:
        sys.stdout.reconfigure(encoding="utf-8")
    except (AttributeError, ValueError):
        pass

    if args.quick:
        args.settle, args.measure = 60, 120

    freqs = sorted(int(f) for f in args.freqs.split(","))
    for f in freqs:
        if not HARD_MIN_FREQ <= f <= HARD_MAX_FREQ:
            sys.exit(f"Frequency {f} outside hard limits ({HARD_MIN_FREQ}-{HARD_MAX_FREQ} MHz)")
    if not HARD_MIN_MV <= args.start_mv <= HARD_MAX_MV:
        sys.exit(f"Starting voltage outside hard limits ({HARD_MIN_MV}-{HARD_MAX_MV} mV)")

    bx = Bitaxe(args.host)
    d = bx.info()
    asic = bx.asic()
    orig_freq = int(round(d["frequency"]))
    orig_mv = int(d["coreVoltage"])

    log(f"Bitaxe {asic.get('deviceModel')} ({asic.get('ASICModel')}) at {args.host} — AxeOS {d.get('version')}")
    log(f"Current: {orig_freq} MHz / {orig_mv} mV | {d.get('hashRate', 0):.0f} GH/s | error {d.get('errorPercentage', 0):.2f}% | "
        f"ASIC {d.get('temp')} °C | VR {d.get('vrTemp')} °C | {d.get('power', 0):.1f} W | fan {d.get('fanspeed', 0):.0f}%")
    log(f"Limits: ASIC ≤ {args.max_temp} °C, VR ≤ {args.max_vr_temp} °C, power ≤ {args.max_power} W, "
        f"voltage ≤ {HARD_MAX_MV} mV | error target ≤ {args.error_target}%")
    per_point = args.settle + args.measure
    log(f"Plan: frequencies {freqs}, starting voltage {args.start_mv} mV, step {VOLTAGE_STEP} mV, "
        f"~{per_point // 60} min per point (estimated total: {len(freqs) * 2 * per_point // 60}-"
        f"{len(freqs) * 3 * per_point // 60} min)")
    if not d.get("autofanspeed"):
        log("WARNING: fan is in manual mode. Automatic fan control is recommended during the test.")

    if args.dry_run:
        log("Dry run: nothing was changed.")
        return

    # Ctrl+C -> KeyboardInterrupt, on Windows too
    signal.signal(signal.SIGINT, signal.default_int_handler)

    results_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "results")
    os.makedirs(results_dir, exist_ok=True)
    csv_path = os.path.join(results_dir, f"autotune-{datetime.now():%Y%m%d-%H%M%S}.csv")
    results: list[Result] = []
    applied = False

    try:
        with open(csv_path, "w", newline="", encoding="utf-8") as fh:
            writer = csv.writer(fh)
            writer.writerow(["time", "freq", "mv", "hashRate", "errorPercentage", "temp", "vrTemp",
                             "power", "fanspeed", "coreVoltageActual", "actualFrequency"])

            mv = args.start_mv
            stop = False
            for freq in freqs:
                best_here = None
                prev_err = None
                while mv <= HARD_MAX_MV:
                    r = run_point(bx, freq, mv, args, writer)
                    fh.flush()
                    results.append(r)
                    if r.status != "ok":
                        stop = True  # more voltage/frequency only runs hotter
                        break
                    if best_here is None or r.valid_hashrate > best_here.valid_hashrate:
                        best_here = r
                    if r.error_pct <= args.error_target:
                        break  # good point: move on to the next frequency at this voltage
                    if prev_err is not None and prev_err - r.error_pct < 0.5:
                        r.notes.append("more voltage did not reduce the error rate")
                        log("  · More voltage no longer reduces the error rate; moving on.")
                        break
                    prev_err = r.error_pct
                    mv += VOLTAGE_STEP

                if stop:
                    log("Limit reached: no further frequency increase.")
                    break
                if best_here is not None:
                    mv = best_here.mv  # next frequency starts at this one's best voltage
                if mv > HARD_MAX_MV:
                    log("Maximum voltage reached: finishing.")
                    break

        ok = [r for r in results if r.status == "ok" and r.samples > 0]
        print_table(results)
        log(f"Full log: {csv_path}")

        if not ok:
            log("No valid operating point. Restoring original settings.")
            return

        best_max = max(ok, key=lambda r: r.valid_hashrate)
        best_eff = min(ok, key=lambda r: r.j_per_th)
        baseline = next((r for r in ok if r.freq == orig_freq and r.mv == orig_mv), None)

        print("Recommended profiles:")
        print(f"  [max] Max hashrate   : {best_max.freq} MHz / {best_max.mv} mV → "
              f"{best_max.valid_hashrate:.0f} valid GH/s, {best_max.power:.1f} W, {best_max.j_per_th:.2f} J/TH, error {best_max.error_pct:.2f}%")
        print(f"  [eff] Max efficiency : {best_eff.freq} MHz / {best_eff.mv} mV → "
              f"{best_eff.valid_hashrate:.0f} valid GH/s, {best_eff.power:.1f} W, {best_eff.j_per_th:.2f} J/TH, error {best_eff.error_pct:.2f}%")
        print(f"  [original]           : {orig_freq} MHz / {orig_mv} mV"
              + (f" → {baseline.valid_hashrate:.0f} valid GH/s, {baseline.j_per_th:.2f} J/TH" if baseline else ""))
        print()

        choice = args.apply
        if choice is None:
            try:
                choice = input("Which profile should be applied? [max/eff/original] (Enter = max): ").strip().lower() or "max"
            except EOFError:
                choice = "original"
        if choice == "max":
            bx.set_point(best_max.freq, best_max.mv)
            log(f"Applied: {best_max.freq} MHz / {best_max.mv} mV (persisted on the Bitaxe)")
            applied = True
        elif choice == "eff":
            bx.set_point(best_eff.freq, best_eff.mv)
            log(f"Applied: {best_eff.freq} MHz / {best_eff.mv} mV (persisted on the Bitaxe)")
            applied = True

    except KeyboardInterrupt:
        log("Interrupted by user.")
        if results:
            print_table(results)
    except AbortTune as e:
        log(f"ABORTED: {e}")
        if results:
            print_table(results)
    finally:
        if not applied:
            try:
                bx.set_point(orig_freq, orig_mv)
                log(f"Original settings restored: {orig_freq} MHz / {orig_mv} mV")
            except Exception as e:  # noqa: BLE001
                log(f"ERROR restoring original settings ({e}). Restore manually: {orig_freq} MHz / {orig_mv} mV")


if __name__ == "__main__":
    main()
