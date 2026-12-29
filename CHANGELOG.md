# Changelog

Every Lottup AxeOS release is listed here, newest first. Versions follow the ESP-Miner release they're based on, plus a Lottup number: `v2.15.4-lottup.2` is the second Lottup release on top of ESP-Miner v2.15.4.

Downloads are on the [releases page](https://github.com/Lottup/lottup-axeos/releases).

## v2.15.4-lottup.7 (2026-12-29)

### New
* **Lottery page for all your miners.** It adds up every miner the Swarm page found: hashrate, odds, power, best shares, achievements and blocks. A table shows each miner, and you can switch back to only this one. The Lottup Wrapped card follows the same choice. Thanks to @meligo.
* **17 more achievements.** Bigger share clubs, longer uptimes, more work done, hashrate, efficiency, nights in a row and a halving. With more miners, the Lottery page also shows three team achievements. Thanks to @meligo.
* **A scoreboard you can read.** Each share shows how close it came to a block, the page says how often to expect a better one, and with a Swarm it lists the best shares of all your miners. The raw fields are behind a Details button. Thanks to @meligo.
* **Autotune: a power limit that fits the board.** 12 V boards start at 90% of their limit instead of 25 W, 5 V boards keep 25 W, and the page shows what the board allows. Thanks to @meligo.

### Fixes
* Numbers follow the interface language on every page, including money amounts and the dashboard ("66,9 °C" and "1,5%" in Portuguese). Thanks to @meligo.
* Autotune: a run that ends on a hardware fault restores the settings it started with, and a full results table no longer writes outside it. Thanks to @meligo.
* Numbers on the Lottery page follow the interface language ("16 258 anos" in Portuguese, "16,258 years" in English). Thanks to @meligo.

## v2.15.4-lottup.6 (2026-12-25)

### New
* **Chips page.** See every ASIC on its own: hashrate, errors and hashing domains, averaged over a minute. Thanks to @meligo.
* **Lost tickets.** The History page shows how much of the time your miner was really mining, and how many hashes the rest cost. Thanks to @meligo.
* **Before and after.** Changed a heatsink, a fan or a setting? The History page compares hashrate, efficiency, temperatures and errors before and after. Thanks to @meligo.
* **What happened.** The History page lists restarts and their reason, power cuts, pool switches, overheating and Wi-Fi drops, so you can see why there's a gap in the chart. Thanks to @meligo.
* **Pool advisor: proven solo pools, and your own server.** Tests the solo pools that have already found a block from where your miner is, ranks them by how fast they answer, and shows their fee. Add your own mining server to compare it too. Thanks to @meligo.

### Fixes
* **Every tooltip in Portuguese.** The 22 tips behind the ? icons and table headers that were still in English (Dashboard, Pool, Network, Swarm) now follow the interface language.
* **Scrollbars that fit the design.** The side menu and tables that scroll sideways get a thin scrollbar in the theme's colours instead of the system's light bar, and the page scrollbar follows the dark or light scheme.
* **Swarm: this miner is always in the list.** The miner you're connected to is added as soon as the page opens, so the totals include it even when the network scan misses it. Thanks to @meligo.
* The web interface unit tests pass again. Thanks to @meligo.

## v2.15.4-lottup.5 (2026-12-24)

### Lottup Wrapped
* **Your year as a solo miner, in one picture.** In December, and in January for the year that just ended, the Lottery page shows a Lottup Wrapped card: hashes done, time mining, best share and how close it came to a block, your closest call of the year, the achievements you unlocked this year and roughly how much electricity it all took. "Download image" saves it as a 1080 x 1350 picture, ready for Instagram, X or Nostr, in English or Portuguese to match the interface.
* Hashes, time and best share are the miner's all-time totals, since AxeOS doesn't keep them per year. The card says so.

### Changes
* **The miner introduces itself as Lottup AxeOS.** Pools now see `lottup-axeos/<ASIC>/<version>` instead of `bitaxe/<ASIC>/<version>` when the miner connects over Stratum V1, and Stratum V2 pools get `lottup-axeos/<version>` in the firmware field. Pools that keep stats by user agent can now tell Lottup AxeOS miners apart. Mining works the same: tested on Public Pool with no rejected shares.
* **Payout address check.** On the Pool page, the Bitcoin address in the User field is checked as you type (bc1 addresses, including taproot, and the older 1... and 3... ones). If the checksum doesn't match, it almost certainly has a typo, so Save stays off until you fix it or pick "Save it anyway". Account names on shared pools aren't touched.
* **Dates in Portuguese.** With the interface in Portuguese, dates read the Portuguese way ("terça, 22 de dezembro", "dezembro de 2026") and times like uptime are in Portuguese too ("3 dias, 4 horas", "Agora mesmo", "há 2 horas"). They switch with the language, no reload needed.

## v2.15.4-lottup.4 (2026-12-20)

### A new look
* **The Lottup look.** The interface now matches lottup.pt: its dark blue-black palette, the Lottup orange as the default accent, Space Grotesk for titles and numbers, Inter for text and JetBrains Mono for labels (all embedded, so they work offline), the Lottup logo in the top bar and browser tab, and green status LEDs. The light and white schemes are still on the Theme page.
* **Cleaner pages everywhere.** Rounded cards without heavy shadows, taller buttons and fields that are easier to tap, tables with a quiet header and row lines, the current page highlighted in the menu, and numbers that don't jitter as they change. Respects reduced motion and shows a focus ring for keyboard users.
* **Clearer Update page.** The Lottup AxeOS card comes first. The stock card is now "Manual update", with the official ESP-Miner release clearly labelled and a note that installing it replaces Lottup AxeOS.

### Know your odds
* **Achievements.** Fourteen milestones on the Lottery page (best share clubs from 1 M to 1 T, near misses, a week and a month without a restart, 1 EH of work, a finished autotune, a block), each with the date it was reached and an optional alert.
* **"A solo miner won."** Every 20 minutes the miner looks at the latest blocks on mempool.space and sends an alert when Solo CK, Public Pool, Braiins Solo or another solo pool finds one. The last solo win shows on the Lottery page.
* **Bitcoin calendar.** The next difficulty change and how it moves your odds, with an alert the day before and after, and a halving countdown with alerts 100, 30, 7 and 1 day before.

### The miner's screen
* **Lottup logo.** At boot the screen shows the <lottup/> wordmark first, drawn pixel by pixel like the stock logos, then the original Bitaxe logo with the board name and version, then the OSMU logo.
* **Wake screen and Sleep screen.** Two buttons in Settings > Display and in Lottup settings. Wake lights the screen for your Sleep period (a minute if it's set to always off), Lottup logo first. Sleep turns it off right away until you wake it or press BOOT. Also as `POST /api/lottup/screen/wake` and `/screen/sleep`.
* **Screen at night.** Turns the screen off during the hours you choose. The BOOT button still wakes it for a moment.

### Updates
* **Automatic updates.** A daily check for a newer Lottup AxeOS release (never the official ESP-Miner ones), one alert per new version and, if you want, a verified install at night.

### Fixes
* The Lottup info screen on the miner now stays up for 10 seconds like the others (it had no delay and flashed by).
* Dashboard: no table lines in the Hashrate card, and no scrollbar in the Best difficulty card.
* Update page: the official release links were nearly invisible on the dark theme.
* Settings buttons wrap on phones instead of running off the screen.
* More of the Settings page is in Portuguese, and very large numbers read properly (9.0 quintillion hashes).

## v2.15.4-lottup.3 (2026-12-19)

A big one. New pages: **Lottery**, **History** and **Lottup settings**.

* **Lottery page.** Real odds of finding a block per day, week, month, year and ten years, the average time to a block, the current reward, your best shares and how close they came.
* **History page.** 15 minute averages of hashrate, ASIC and regulator temperature, power, fan and ASIC errors, kept for 30 days on flash so they survive restarts and updates.
* **Electricity cost.** Normal and cheap-hours prices per kWh. The Lottery page shows the cost per day, month and year, and what finding a block would cost on average; the History page shows what each period actually cost.
* **Alerts** through ntfy and Telegram: block found, new best share, a share above your threshold, overheating, pool unreachable and back, pool or payout settings changed, autotune finished or adjusted.
* **Daily summary** at a time you choose: average hashrate, time mining, shares, best share, energy, cost and the odds for the year.
* **Hashrate watchdog.** Alerts, and optionally restarts mining, when the hashrate stays below a share of what's expected or the pool stops accepting shares. At most three restarts in six hours. Includes a test button.
* **Keep tuned.** Small automatic corrections between autotune runs: a step down when it runs hot, a little more voltage when ASIC errors creep up, and back up when there's room again. Judges heat by fan headroom, since the fan holds the temperature steady.
* **Tariff schedule.** One frequency and voltage for cheap hours, another for the rest of the day, with a time zone setting (Portugal by default).
* **Payout lock.** Optional password for pool and payout settings, firmware updates and the Lottup settings. A long press on the BOOT button opens it for 10 minutes. Five wrong tries block unlocking for a minute.
* **Backup and restore.** One file with all settings, including pools and alert settings. Wi-Fi is never touched on restore.
* **Updates from the miner.** "Check for updates" on the Update page finds the latest Lottup AxeOS release on GitHub and installs it, after checking the download against its published SHA-256.
* **Automatic rollback.** Three crashes in a row shortly after boot switch the miner back to the previous firmware.
* **Works on phones, tablets and desktops.** Every page checked at 375, 768, 1024 and 1440 px.
* **Portuguese (PT-PT) interface.** An EN | PT switch in the top bar. Translation happens on screen against a dictionary, so the original AxeOS pages are covered too without changing their templates.
* **Near misses.** An urgent alert for a share above 1/N of a block (1/100,000 by default), the closest call kept on flash and shown on the Lottery page with confetti the first time you see it.
* **Lifetime stats** on the Lottery page: hashes done, time mining, and the chance so far from the real hash count.
* **Share card.** A PNG with your hashrate, best share, odds and lifetime hashes, ready to post.
* **Cooling trend.** Fan effort per watt over three days compared with the best seen; an alert at 30% worse, and a reset button after cleaning.
* **Quick re-tune.** Starts from the current settings, adds a little voltage if needed, then fine-tunes and confirms. About half an hour.
* **Pool advisor.** Connection time to well-known solo pools and to your own, with their published fees.
* **Payout check.** On solo pools, each job's coinbase is decoded and the share of the reward going to exactly your address is checked (outputs that can't be decoded never count as yours). Below the minimum (95% by default, to allow small pool fees), an urgent alert goes out and mining can optionally pause until the pool pays you again. Shared pools and accounts like NiceHash are recognised and skipped.
* **Hardware health alerts.** Fan set to spin but not turning, input voltage below 96% of nominal, and a weak Wi-Fi signal (below -78 dBm for 10 minutes), each with an all-clear when it recovers.
* **Finer autotune.** After the coarse search it tries about 6 MHz steps above the best point (or a little less voltage for the efficiency profile), then measures the winner for 8 minutes before settling on it.
* **Quiet mode.** Caps the fan always or during set hours, steps the frequency down if the chip gets too warm with the fan capped, and restores it afterwards. Keep tuned pauses meanwhile.
* **Network context** on the Lottery page (opt-in): Bitcoin price, block value, average reward per year and the next difficulty change, loaded by the browser from mempool.space.
* **Lottup page on the miner's screen**: best share, odds per year, and the autotune state or current frequency and voltage.
* **Home Assistant guide** in `doc/home-assistant.md`: sensors, energy dashboard, controls and automations over the REST API.
* **Autotune survives a restart.** If the miner restarts in the middle of a run, it boots back on your original settings and the Autotune page tells you what happened.
* Removed the Whitepaper link and its PDF. The firmware is about 180 KB smaller.
* New API under `/api/lottup/`: `settings`, `history`, `backup`, `unlock`, `lock`, `password`, `alerts/test`, `summary/test`, `watchdog/test`, `update/check`, `update/install`, `update/status`. `POST /api/autotune` also takes `{"action":"keepTuned","enabled":true}`.

## v2.15.4-lottup.2 (2026-12-18)

* **Autotune built into the firmware.** A new Autotune page in the web interface finds the best frequency and core voltage for your chip and applies it, with no computer needed. Pick max hashrate or max efficiency, set your temperature and power limits, and watch the results come in. Limits are checked every second and the original settings come back if you stop the run or something goes wrong.
* The PC version of the autotune is now part of this repository, in [`autotune/`](autotune/).
* New API: `GET /api/autotune` for the status and results, `POST /api/autotune` with `{"action":"start"}` or `{"action":"stop"}`.

## v2.15.4-lottup.1 (2026-12-18)

The first release, based on ESP-Miner v2.15.4.

* Lottup AxeOS name in the browser tab, the top bar of the web interface and the boot screen on the device.
