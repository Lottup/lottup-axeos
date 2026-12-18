# Lottup AxeOS

Custom firmware for the [Bitaxe](https://github.com/bitaxeorg/bitaxe), made for people who mine solo at home and are hoping to hit a block on their own.

It's built on top of [ESP-Miner](https://github.com/bitaxeorg/ESP-Miner), the open source firmware behind AxeOS. All the hard work of talking to the ASIC, the pool and the power hardware comes from there. Lottup AxeOS adds its own touches on top and tries to stay close to upstream, so new ESP-Miner releases can be brought in easily.

## What's different

* **Autotune, built in.** Open the Autotune page, pick max hashrate or max efficiency, set your limits and press start. The miner steps through frequency and voltage points on its own, measures each one and applies the best. No computer needed. On a Bitaxe Gamma it took the ASIC error rate from around 10% down to 2.5% and gave about 15% more useful hashrate.
* **Lottup AxeOS branding** in the web interface and on the device screen at boot.
* **The original autotune script** is still in [`autotune/`](autotune/) if you'd rather run it from your computer, or against a Bitaxe on stock firmware.

What's coming next:

* Automatic re-tuning when the room gets warmer or cooler.
* A "lottery" page with your real odds of finding a block, and a history of your best shares.
* Alerts for a big share, a found block, overheating or the miner going offline.

## Installing

You don't need any cables. If your Bitaxe already runs AxeOS, you can update it from the browser:

1. Download `esp-miner.bin` from the [latest release](https://github.com/Lottup/lottup-axeos/releases/latest).
2. Open your Bitaxe in the browser and go to **Update**.
3. Upload the file under **Firmware** and wait for the device to restart.

Your Wi-Fi, pools and tuning settings stay as they were.

So far it has been tested on a **Bitaxe Gamma (601, BM1370)**. Other ESP32-S3 based Bitaxes running AxeOS 2.15 should work too, but I haven't tried them yet. If you do, please open an issue and tell me how it went.

### Going back

Changed your mind? Download `esp-miner.bin` from the [official ESP-Miner releases](https://github.com/bitaxeorg/ESP-Miner/releases) and upload it the same way.

If an update ever leaves your Bitaxe unable to start, it can always be recovered over USB with an official factory image. The steps are in [flashing.md](flashing.md).

## Releases

Every new version is published on the [releases page](https://github.com/Lottup/lottup-axeos/releases) with a ready-to-upload `esp-miner.bin`, and listed in the [changelog](CHANGELOG.md).

## Building it yourself

You'll need [ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/get-started/) v6.1 and [Node.js](https://nodejs.org/) for the web interface.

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

## What's in here

| Path | What it is |
|---|---|
| `main/`, `components/` | The firmware, from ESP-Miner |
| `main/http_server/axe-os/` | The web interface (Angular) |
| `autotune/` | The autotune tool that runs on your computer |
| `doc/ESP-Miner.md` | The original ESP-Miner readme |

## A word of honesty

No firmware can make the ASIC hash faster than the hardware allows. Tuning gets you a bit more out of your chip, but solo mining with a single Bitaxe is still a lottery with very long odds. Lottup AxeOS just tries to make sure you're holding as many tickets as your miner can give you, at a sensible power cost.

Running at higher voltage or frequency means more heat and more wear. Use it at your own risk.

## Credits and license

Lottup AxeOS would not exist without [ESP-Miner](https://github.com/bitaxeorg/ESP-Miner) and everyone at [bitaxeorg](https://github.com/bitaxeorg) and [OSMU](https://osmu.xyz) who builds it. This is an independent project and is not affiliated with them.

Like ESP-Miner, it is released under the [GPL-3.0](LICENSE).
