# Roadmap

What's planned for Lottup AxeOS. Ticked items are done and tested on a real Bitaxe; they ship in the next release.

## Released in v2.15.4-lottup.3

### Done
- [x] Autotune survives a restart mid-run (original settings come back on boot)
- [x] Removed the Whitepaper link and PDF (about 180 KB smaller)
- [x] Lottery page: real odds of finding a block, expected time, reward, best shares
- [x] History page: 15 minute averages for 30 days, kept on flash
- [x] Alerts through ntfy and Telegram: block found, best share, big share, overheating, pool down, payout changed, autotune
- [x] Keep tuned: small automatic corrections between autotune runs
- [x] Tariff schedule: one operating point for cheap hours, another for peak
- [x] Payout lock: optional password for pools, payout address, firmware updates and Lottup settings, with a BOOT button override
- [x] Automatic rollback to the previous firmware after three crashes in a row

### Also in this release
1. [x] **Hashrate watchdog**: alert, and optionally restart mining, when the hashrate stays below about 70% of what's expected for 10 minutes
2. [x] **Electricity cost**: price per kWh (cheap and peak), cost per day, month and year on the History and Lottery pages
3. [x] **Daily summary alert**: best share of the day, average hashrate, uptime, kWh and cost
4. [x] **Settings backup**: export and import pools, Wi-Fi, tuning, alerts and schedule as a file
5. [x] **Update from GitHub**: a "Check for updates" button that finds and installs the latest Lottup AxeOS release
6. [x] Update the README and changelog for everything above

## Later
- [x] Payout check: make sure a block found on a solo pool would pay your address
- [x] Hardware health alerts: fan, power supply, Wi-Fi
- [x] Cooling getting worse over weeks (time to clean the heatsink)
- [x] Lifetime lottery stats and "near miss" celebrations
- [x] Pool advisor: latency and fees of the solo pools
- [x] Share card image for social media
- [x] Web interface in Portuguese (PT-PT), with English kept
- [ ] Install as an app on the phone (PWA)
- [ ] Optional password for the whole web interface
- [x] Quiet mode: a fan speed cap, with the frequency lowered to stay within temperature
- [x] Lottup page on the miner's own screen: best share, yearly odds, autotune state
- [x] Finer autotune: about 6 MHz steps around the best point and a longer final measurement
- [x] Quick re-tune that starts from the current settings instead of from scratch
- [x] Network context: block value in your currency, next difficulty change
- [x] Home Assistant integration (REST, documented in doc/home-assistant.md; MQTT left out to save memory)
- [ ] Bring in ESP-Miner v2.16 (waiting for the stable release)
- [ ] Multi-miner dashboard, if more Bitaxes join
