# Changelog

Every Lottup AxeOS release is listed here, newest first. Versions follow the ESP-Miner release they're based on, plus a Lottup number: `v2.15.4-lottup.2` is the second Lottup release on top of ESP-Miner v2.15.4.

Downloads are on the [releases page](https://github.com/Lottup/lottup-axeos/releases).

## Unreleased

* **Autotune survives a restart.** If the miner restarts in the middle of an autotune run (a power cut, an update), it now boots back on your original settings instead of the point that was being tested, and the Autotune page tells you what happened.
* Removed the Whitepaper link from the menu, along with the PDF it opened. The firmware is about 180 KB smaller.

## v2.15.4-lottup.2 (2026-12-18)

* **Autotune built into the firmware.** A new Autotune page in the web interface finds the best frequency and core voltage for your chip and applies it, with no computer needed. Pick max hashrate or max efficiency, set your temperature and power limits, and watch the results come in. Limits are checked every second and the original settings come back if you stop the run or something goes wrong.
* New API: `GET /api/autotune` for the status and results, `POST /api/autotune` with `{"action":"start"}` or `{"action":"stop"}`.

## v2.15.4-lottup.1 (2026-12-18)

The first release, based on ESP-Miner v2.15.4.

* Lottup AxeOS name in the browser tab, the top bar of the web interface and the boot screen on the device.
* The autotune tool is now part of this repository, in [`autotune/`](autotune/).
