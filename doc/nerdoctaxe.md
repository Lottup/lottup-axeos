# NerdOctaxe Gamma Rev 3.1 (including the 3.1 ULTRA)

**Experimental. This port has run on one Rev 3.1 board so far, for less than a day.** It drives a regulator that can deliver more than 200 W. Stay with the miner during the first runs and be ready to pull the plug.

Only boards with the TPS53667 regulator (Rev 3.x) are supported. On a Rev 2.x board (TPS53647) the ASICs stay off: the firmware doesn't recognise the board, or reports the wrong regulator if you set the board version yourself.

The hardware details and regulator settings come from [ESP-Miner-NerdQAxePlus](https://github.com/shufps/ESP-Miner-NerdQAxePlus) and the [Rev 3.1 board files](https://github.com/BitMaker-hub/NerdOCTAXE-Gamma).

## Installing

### From the vendor web page (no USB needed)

The vendor firmware doesn't store a board version, so on the first start this firmware recognises the board by its hardware: the regulator pin, the fan controller and the three temperature sensors. If one is missing, the ASICs stay off.

1. Write down your frequency, voltage and pool settings, and keep a USB-C data cable at hand.
2. Name the file exactly `esp-miner-NerdOCTAXE-Gamma.bin`, the vendor page refuses any other name. Upload it there as the firmware, not as the website.
3. The miner restarts with your Wi-Fi and pools, at 600 MHz / 1150 mV. Other settings start at their defaults. Check the pools: Stratum V2 pools aren't carried over correctly and have to be set again.

The vendor firmware stays on the miner until a later update overwrites it. If this firmware crashes three times in a row it goes back by itself. That doesn't cover a start that hangs or loses Wi-Fi: then use USB.

### Over USB

1. **Back up the whole flash first.** This is your way back:
   ```
   esptool.py --chip esp32s3 read_flash 0 0x1000000 nerdoctaxe-backup.bin
   ```
2. Edit the Wi-Fi and pool settings in `config-nerdoctaxe-3.1.cvs`. **The pool user in it is an example: put in your own address.**
3. Build the image and flash it (this replaces the vendor settings):
   ```
   idf.py build
   python $IDF_PATH/components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py generate config-nerdoctaxe-3.1.cvs config.bin 0x6000
   ./merge_bin.sh -c nerdoctaxe.bin
   esptool.py --chip esp32s3 write_flash 0 nerdoctaxe.bin
   ```

## Going back to the vendor firmware

**Over USB, always works:** `esptool.py --chip esp32s3 write_flash 0 nerdoctaxe-backup.bin`. This restores everything, including the vendor settings. If the port doesn't show up, hold BOOT while plugging in USB: that mode is built into the chip and can't be overwritten.

**In the browser, while the miner is on your Wi-Fi:**

1. Download `esp-miner-NerdOCTAXE-Gamma.bin` and `www.bin` from the same [vendor release](https://github.com/shufps/ESP-Miner-NerdQAxePlus/releases).
2. Open `http://<address>/recovery` and upload `www.bin`. The miner restarts; wait a minute.
3. Open `/recovery` again and upload `esp-miner-NerdOCTAXE-Gamma.bin` as firmware. The miner restarts with the vendor firmware.
4. Check the frequency, voltage and fan settings: they don't all carry over.

If you locked the settings with a password, unlock them on the Lottup settings page before step 2.

## Updating

The online updater only offers and installs versions that support this board. When you upload `esp-miner.bin` yourself, nothing checks that: an older version doesn't know the board, and the ASICs stay off until you install the right one again.

## First run

1. Watch the serial log. Before any ASIC power you should see the TPS53667 configured, three plausible temperatures and fan speeds. If the regulator doesn't confirm a setting that protects the board, the ASICs stay off and the log says `The regulator didn't accept register 0x..`. Other `Register 0x..: wrote .., read ..` lines are settings it rounded: check them before going on.
2. It starts at 600 MHz / 1150 mV, about 9.5 TH/s and 135-140 W according to the vendor; 135 W was measured on a Rev 3.1 board. The supplied 216 W power supply gets very hot above about 175 W. Compare the power reading with a meter at the wall.
3. Let it run for an hour, check that the power cable and connector stay cool, then try the autotune.

## Pushing it with autotune

The supplied power supply is 12 V 18 A (216 W). The power reading is taken at the regulator input, so the fans and display come on top.

* **Max power** depends on your power supply: enter at most 80% of its rating. It starts at 160 W, which suits the supplied one, and can go up to 200 W. The board itself is marked 12 V 15 A (180 W).
* The run also backs off when the input drops below 11.4 V: then the supply or its cable can't keep up.
* The search goes from 550 MHz / 1100 mV up to 800 MHz / 1250 mV and stops at your power, temperature or error limit. In practice power or heat decides where it ends.
* A full run takes one to two hours.
* **Give each chip its own frequency at the end** (on by default): the eight chips share one voltage, but not all of them are equally good. After the common setting is found, each chip goes up to four steps of 6.25 MHz up or down, depending on its own error rate. That adds up to half an hour. The page shows the result per chip, and the serial log shows each chip's error rate per round. If the total comes out lower than before, the chips go back to the common frequency. Not tested on hardware yet: compare the hashrate per chip on the Chips page before and after.
* If a run ends on the temperature limit, more airflow gains more than more voltage.

## When it turns the ASICs off

These need a restart to clear. The reason is shown on the dashboard and, once mining has started, sent as an alert:

* the regulator reports a fault, loses its settings or stops answering
* the regulator doesn't confirm its protection settings at the start
* a temperature sensor fails for 2 seconds
* one of the two fans doesn't turn. Both connectors need a fan with a speed wire. A fan that stalls at a low speed first gets at least 50% for 10 seconds
* the power reading fails for 5 seconds
* more than 200 W for 3 seconds
* more than 80 °C (ASIC) or 95 °C (regulator) for a second, when the normal overheat protection below doesn't act
* not all 8 ASICs are found

These checks run in their own task. If that task hangs for 15 seconds, the power goes off and the miner restarts.

At 75 °C (ASIC) or 90 °C (regulator) it stops, cools down and continues at a lower setting, like the other boards. Frequency and voltage are capped at 850 MHz and 1300 mV whatever the settings say.
