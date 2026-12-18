# lottup-axe

Tools to get the most out of a [Bitaxe](https://github.com/bitaxeorg) solo Bitcoin miner — playing the "lottery" of finding a block on your own.

These tools run on your computer and talk to the Bitaxe through the AxeOS REST API. **They do not modify the firmware.**

## Tools

### `autotune/` — frequency & core voltage tuning

Finds the best frequency/voltage operating point for **your** unit (every chip is different — the silicon lottery).

- Steps through frequencies (490 → 650 MHz by default); for each one, raises the core voltage in 25 mV steps until the ASIC error rate drops below the target (3%).
- Measures hashrate, ASIC error rate, ASIC and voltage-regulator (VR) temperatures, power draw and fan speed.
- At the end it proposes two profiles — **max hashrate** and **max efficiency** (J/TH) — and applies the one you choose.

**Safety**
- Limits checked on every sample (10 s): ASIC ≤ 68 °C, VR ≤ 80 °C, power ≤ 25 W (all configurable).
- Hard bounds built into the script: 400–700 MHz and 1000–1250 mV (the firmware does not validate these values).
- On Ctrl+C, errors, loss of connection or firmware overheat mode, the **original settings are restored**.

**Usage** (Python 3.10+, no dependencies):

```bash
cd autotune
python bitaxe_autotune.py --host 192.168.1.50 --dry-run   # show current state and plan, change nothing
python bitaxe_autotune.py --host 192.168.1.50             # full autotune (~1h20–2h)
python bitaxe_autotune.py --host 192.168.1.50 --quick     # shorter measurements (~half the time)
python bitaxe_autotune.py --host 192.168.1.50 --max-temp 65 --max-power 22
python bitaxe_autotune.py --host 192.168.1.50 --apply eff # apply the efficiency profile without asking
```

The host can also be set once with the `BITAXE_HOST` environment variable.

Every sample is logged to `autotune/results/autotune-<timestamp>.csv`.

> **Note:** "valid hashrate" is an estimate — hashrate × (1 − ASIC error rate) — used to compare operating points against each other.

## Tested on

| Model | ASIC | Firmware |
|---|---|---|
| Bitaxe Gamma (601) | BM1370 | AxeOS v2.15.4 |

## Disclaimer

Overclocking increases power draw, heat and wear. Use at your own risk. No software can raise your odds of finding a block beyond the hashrate your hardware actually delivers.

## License

[GPL-3.0](LICENSE), the same as ESP-Miner.
