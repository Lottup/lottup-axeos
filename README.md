<div align="center">

# Lottup AxeOS

Custom firmware for the [Bitaxe](https://github.com/bitaxeorg/bitaxe), made for people who mine solo at home and are hoping to hit a block on their own.

**[Download the latest release](https://github.com/Lottup/lottup-axeos/releases/latest)** · English and Portuguese · works on phone, tablet and desktop

<img src="./doc/assets/cover.svg" width="100%" alt="A solo mining lottery ticket for a Bitaxe Gamma tuned by Lottup AxeOS: 1.21 TH/s, odds of a block 1 in 15,000 per year, best share 915.43 M, prize 3.13 BTC" />

<sub>A Bitaxe Gamma's ticket, December 2026. Every hash is a draw.</sub>

</div>

It's built on top of [ESP-Miner](https://github.com/bitaxeorg/ESP-Miner), the open source firmware behind AxeOS. All the hard work of talking to the ASIC, the pool and the power hardware comes from there. Lottup AxeOS adds its own touches on top and tries to stay close to upstream, so new ESP-Miner releases can be brought in easily.

## What's different

**Get more out of your chip**
* **Autotune, built in.** Pick max hashrate or max efficiency, set your limits and press start. The miner steps through frequency and voltage points on its own, measures each one and applies the best. No computer needed. On a Bitaxe Gamma it took the ASIC error rate from around 10% down to under 1% and gave about 27% more useful hashrate than stock.
* **Quick re-tune.** Starts from your current settings and fine-tunes in about half an hour.
* **Keep tuned.** Between runs, the miner makes small corrections on its own as the room warms up or cools down, and never goes past the point the autotune found.
* **Quiet mode.** Cap the fan all the time or just at night; the frequency comes down a little if needed and goes back up afterwards.
* **Tariff schedule.** On a time-of-use tariff, run one setting during the cheap hours and another the rest of the day.

**Know what's going on**
* **Lottery page.** Your real odds of finding a block per day, month and year, how close your best shares came, and what a block would pay.
* **History.** 15 minute averages of hashrate, temperature, power and errors, kept for 30 days and surviving restarts.
* **Electricity cost.** Enter what you pay per kWh (with a cheaper rate for off-peak hours if you have one) and see the cost per day, month and year.
* **Alerts on your phone** through [ntfy](https://ntfy.sh) or Telegram: a found block, a new best share, a share above your own threshold, overheating, losing the pool, changed payout settings, and autotune news. Plus a daily summary with the last 24 hours at a glance.
* **Near misses and lifetime stats.** An alert and confetti when a share comes within 1/100,000 of a block, your closest call ever, the hashes done since day one, and a share card to post.
* **Lottup Wrapped.** Every December, your year as a solo miner in one picture to share: hashes, time mining, best share, closest call, achievements and electricity.
* **Cooling check.** Notices when the fan has to work harder and harder for the same power, a sign the heatsink needs cleaning.
* **Pool advisor.** Measures how quickly the miner reaches the known solo pools and yours.
* **Hashrate watchdog.** If the hashrate stays well below what it should be, or the pool stops accepting shares, you get told and mining can restart on its own.
* **Network context.** The Bitcoin price, what a block is worth and the next difficulty change, on the Lottery page (optional, loaded from mempool.space).
* **On the miner's screen.** A Lottup page with your best share, the odds for the year and what the autotune is doing.
* **Home Assistant.** Ready-to-paste sensors, controls and automations in [doc/home-assistant.md](doc/home-assistant.md).

* **In English or Portuguese.** Switch between EN and PT (Portugal) in the top bar.

**Stay safe**
* **Payout check.** On solo pools, every piece of work is checked to make sure a found block would actually pay your address. If it wouldn't, you get an urgent alert, and mining can pause until it's fixed.
* **Typo check on your address.** The Bitcoin address you type on the Pool page is checked against its checksum, so a mistyped address can't be saved by accident.
* **Hardware health alerts.** A fan that stops spinning, a power supply that sags or a Wi-Fi signal that keeps dropping: you hear about it before it costs you.
* **Payout lock.** An optional password protects your pools and payout address, firmware updates and these settings. Forgot it? Hold the BOOT button on the miner.
* **Automatic rollback.** If a new firmware keeps crashing right after boot, the miner goes back to the previous one by itself.
* **Backup and restore** of all your settings in one file.
* **Updates from the miner.** Check for a new Lottup AxeOS and install it from the Update page. Every download is checked against its published checksum before the miner boots it.

The original autotune script is still in [`autotune/`](autotune/) if you'd rather run it from your computer, or against a Bitaxe on stock firmware.

## Installing

You don't need any cables. If your Bitaxe already runs AxeOS, you can update it from the browser:

1. Download `esp-miner.bin` from the [latest release](https://github.com/Lottup/lottup-axeos/releases/latest).
2. Open your Bitaxe in the browser and go to **Update**.
3. Under **Manual update**, upload the file with **Update Firmware** and wait for the device to restart.

Your Wi-Fi, pools and tuning settings stay as they were. Once you're on Lottup AxeOS 3 or later, future updates can be installed straight from the **Update** page.

Pools see the miner as `lottup-axeos/<ASIC>/<version>` instead of `bitaxe/...` (from Lottup AxeOS 5 on). Nothing else about how it mines changes.

So far it has been tested on a **Bitaxe Gamma (601, BM1370)**. Other ESP32-S3 based Bitaxes running AxeOS 2.15 should work too, but I haven't tried them yet. If you do, please open an issue and tell me how it went.

### Going back

Changed your mind? Download `esp-miner.bin` from the [official ESP-Miner releases](https://github.com/bitaxeorg/ESP-Miner/releases) and upload it the same way.

If an update ever leaves your Bitaxe unable to start, it can always be recovered over USB with an official factory image. The steps are in [flashing.md](flashing.md).

## Releases

Every new version is published on the [releases page](https://github.com/Lottup/lottup-axeos/releases) with a ready-to-upload `esp-miner.bin`, and listed in the [changelog](CHANGELOG.md).

## Building it yourself

You'll need [ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/get-started/) v6.0.2 or later (releases are built with v6.1) and [Node.js](https://nodejs.org/) for the web interface.

```bash
git clone --recursive https://github.com/Lottup/lottup-axeos.git
cd lottup-axeos
idf.py build
```

The firmware ends up in `build/esp-miner.bin`. You can upload it from the web interface as above, or straight from the command line:

```bash
python tools/upload2device.py 192.168.1.50
```

On Windows, keep the project in a path without spaces or accented letters (something like `C:\dev\lottup-axeos`). The ESP-IDF tools don't cope well with them.

The original ESP-Miner documentation, including Docker builds and bitaxetool, lives in [doc/ESP-Miner.md](doc/ESP-Miner.md).

Want to help? Pull requests are welcome; [CONTRIBUTING.md](CONTRIBUTING.md) explains how to build, test and keep changes easy to merge.

## What's in here

| Path | What it is |
|---|---|
| `main/`, `components/` | The firmware, from ESP-Miner |
| `main/lottup/` | Everything Lottup adds to the firmware: alerts, history, watchdog, schedule, lock, backup, updates |
| `main/tasks/autotune_task.c` | The on-device autotune and Keep tuned |
| `main/http_server/axe-os/` | The web interface (Angular) |
| `autotune/` | The autotune tool that runs on your computer |
| `doc/home-assistant.md` | Using Lottup AxeOS from Home Assistant |
| `doc/ESP-Miner.md` | The original ESP-Miner readme |

## A word of honesty

No firmware can make the ASIC hash faster than the hardware allows. Tuning gets you a bit more out of your chip, but solo mining with a single Bitaxe is still a lottery with very long odds: at about 1.2 TH/s that's roughly a 1 in 15,000 chance per year at today's network difficulty. Lottup AxeOS just tries to make sure you're holding as many tickets as your miner can give you, at a sensible power cost.

Running at higher voltage or frequency means more heat and more wear. Use it at your own risk.

## Credits and license

Lottup AxeOS would not exist without [ESP-Miner](https://github.com/bitaxeorg/ESP-Miner) and everyone at [bitaxeorg](https://github.com/bitaxeorg) and [OSMU](https://osmu.xyz) who builds it. This is an independent project and is not affiliated with them.

Like ESP-Miner, it is released under the [GPL-3.0](LICENSE).
