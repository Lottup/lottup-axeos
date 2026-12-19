# Roadmap

What's planned for Lottup AxeOS. Ticked items are done and tested on a real Bitaxe; they ship in the next release.

## Next release: v2.15.4-lottup.3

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

### To do
1. [x] **Hashrate watchdog**: alert, and optionally restart mining, when the hashrate stays below about 70% of what's expected for 10 minutes
2. [x] **Electricity cost**: price per kWh (cheap and peak), cost per day, month and year on the History and Lottery pages
3. [x] **Daily summary alert**: best share of the day, average hashrate, uptime, kWh and cost
4. [x] **Settings backup**: export and import pools, Wi-Fi, tuning, alerts and schedule as a file
5. [x] **Update from GitHub**: a "Check for updates" button that finds and installs the latest Lottup AxeOS release
6. [x] Update the README and changelog for everything above

## Later
- [ ] Quiet mode: a fan speed cap, with the frequency lowered to stay within temperature
- [ ] Lottup page on the miner's own screen: best share, yearly odds, autotune state
- [ ] Finer autotune: 6.25 MHz steps, longer final measurement, quick re-tune from the last best point
- [ ] Network context: block reward in euros, next difficulty change, recent solo blocks
- [ ] Home Assistant integration over MQTT
- [ ] Bring in ESP-Miner v2.16
- [ ] Multi-miner dashboard, if more Bitaxes join
