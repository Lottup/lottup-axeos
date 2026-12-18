# lottup-axe

A small toolkit for people running a [Bitaxe](https://github.com/bitaxeorg) at home and hoping to hit a Bitcoin block on their own.

Everything here runs on your computer and talks to the Bitaxe through the AxeOS API. Nothing gets flashed and the firmware stays exactly as it is.

## autotune

No two ASIC chips are the same. Two identical Bitaxes can need different voltages to run cleanly at the same frequency, so the stock settings are rarely the best ones for your particular unit. The autotune script finds them for you.

It starts at a low frequency and works its way up. At each step it raises the core voltage a little at a time until the chip stops making errors, then moves on to the next frequency. While it does that it keeps an eye on hashrate, ASIC error rate, chip and regulator temperatures, power draw and fan speed.

When it's done you get a table with every point it tried and two suggestions:

* **max hashrate**, if you want as many lottery tickets as possible
* **max efficiency**, if you'd rather keep the power bill down

You pick one and it applies it. Or you keep what you had.

### Staying safe

Overclocking is where you can actually hurt the hardware, so the script is careful about it:

* Every reading (every 10 seconds) is checked against your limits. By default that's 68 °C on the chip, 80 °C on the voltage regulator and 25 W of power. If anything goes over, it backs off and stops pushing.
* Frequency is locked between 400 and 700 MHz and voltage between 1000 and 1250 mV. The firmware itself will accept almost any number, so the script draws the line.
* If you press Ctrl+C, the Bitaxe stops answering or something unexpected happens, your original settings go back on.

One thing to keep in mind: if you close the terminal window, the script gets killed on the spot and has no chance to restore anything. Use Ctrl+C instead.

### Running it

You need Python 3.10 or newer. There's nothing to install.

```bash
cd autotune

# see what it would do without touching anything
python bitaxe_autotune.py --host 192.168.1.50 --dry-run

# full run, takes about 1h20 to 2h
python bitaxe_autotune.py --host 192.168.1.50

# quicker run with shorter measurements, a bit less reliable
python bitaxe_autotune.py --host 192.168.1.50 --quick

# your own limits
python bitaxe_autotune.py --host 192.168.1.50 --max-temp 65 --max-power 22

# apply the efficiency profile at the end without asking
python bitaxe_autotune.py --host 192.168.1.50 --apply eff
```

If you don't want to type the address every time, set `BITAXE_HOST` once.

Every reading is saved to `autotune/results/` as a CSV file, in case you want to make your own charts.

The "valid hashrate" in the results is an estimate: the reported hashrate minus the share of work the chip got wrong. It's good for comparing settings against each other, just don't treat it as an exact number.

## Tested on

| Model | ASIC | Firmware |
|---|---|---|
| Bitaxe Gamma (601) | BM1370 | AxeOS v2.15.4 |

If you run it on another model, I'd love to hear how it went.

## A word of honesty

Tuning can get you maybe 10 to 30% more hashrate, or the same hashrate for less power. It won't change the fact that solo mining with a single Bitaxe is a lottery with very long odds. It just gets you a few more tickets.

Overclocking also means more heat, more power and more wear. Use it at your own risk.

## License

[GPL-3.0](LICENSE), same as ESP-Miner.
