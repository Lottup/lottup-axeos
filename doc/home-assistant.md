# Lottup AxeOS in Home Assistant

You can watch and control your miner from [Home Assistant](https://www.home-assistant.io/) using its built-in
[RESTful integration](https://www.home-assistant.io/integrations/rest/). Nothing needs to be installed on the
miner: Home Assistant simply reads the same API the web interface uses.

Replace `192.168.1.50` with your miner's address everywhere below. Giving the miner a fixed address in your
router helps, so it doesn't move.

## Sensors

Add this to your `configuration.yaml` and restart Home Assistant:

```yaml
rest:
  - resource: http://192.168.1.50/api/system/info
    scan_interval: 30
    sensor:
      - name: "Bitaxe hashrate"
        unique_id: bitaxe_hashrate
        value_template: "{{ value_json.hashRate | round(0) }}"
        unit_of_measurement: "GH/s"
        state_class: measurement
        icon: mdi:pickaxe
      - name: "Bitaxe hashrate 1h"
        unique_id: bitaxe_hashrate_1h
        value_template: "{{ value_json.hashRate_1h | round(0) }}"
        unit_of_measurement: "GH/s"
        state_class: measurement
      - name: "Bitaxe ASIC temperature"
        unique_id: bitaxe_asic_temp
        value_template: "{{ value_json.temp | round(1) }}"
        unit_of_measurement: "°C"
        device_class: temperature
        state_class: measurement
      - name: "Bitaxe regulator temperature"
        unique_id: bitaxe_vr_temp
        value_template: "{{ value_json.vrTemp }}"
        unit_of_measurement: "°C"
        device_class: temperature
        state_class: measurement
      - name: "Bitaxe power"
        unique_id: bitaxe_power
        value_template: "{{ value_json.power | round(1) }}"
        unit_of_measurement: "W"
        device_class: power
        state_class: measurement
      - name: "Bitaxe fan"
        unique_id: bitaxe_fan
        value_template: "{{ value_json.fanspeed | round(0) }}"
        unit_of_measurement: "%"
        state_class: measurement
      - name: "Bitaxe ASIC errors"
        unique_id: bitaxe_errors
        value_template: "{{ value_json.errorPercentage | round(2) }}"
        unit_of_measurement: "%"
        state_class: measurement
      - name: "Bitaxe frequency"
        unique_id: bitaxe_frequency
        value_template: "{{ value_json.frequency }}"
        unit_of_measurement: "MHz"
      - name: "Bitaxe core voltage"
        unique_id: bitaxe_core_voltage
        value_template: "{{ value_json.coreVoltage }}"
        unit_of_measurement: "mV"
      - name: "Bitaxe best share"
        unique_id: bitaxe_best_share
        value_template: "{{ value_json.bestDiff }}"
        state_class: measurement
      - name: "Bitaxe shares accepted"
        unique_id: bitaxe_shares
        value_template: "{{ value_json.sharesAccepted }}"
        state_class: total_increasing
      - name: "Bitaxe firmware"
        unique_id: bitaxe_firmware
        value_template: "{{ value_json.version }}"
    binary_sensor:
      - name: "Bitaxe block found"
        unique_id: bitaxe_block_found
        value_template: "{{ value_json.blockFound | int > 0 }}"
        icon: mdi:party-popper
      - name: "Bitaxe mining"
        unique_id: bitaxe_mining
        value_template: "{{ not value_json.miningPaused and value_json.hashRate > 0 }}"
        device_class: running

  - resource: http://192.168.1.50/api/autotune
    scan_interval: 60
    sensor:
      - name: "Bitaxe autotune"
        unique_id: bitaxe_autotune
        value_template: "{{ value_json.state }}"
        json_attributes:
          - message
```

## Energy dashboard

To see the miner in Home Assistant's energy dashboard, turn its power into energy with a
[Riemann sum integral](https://www.home-assistant.io/integrations/integration/) helper:

```yaml
sensor:
  - platform: integration
    source: sensor.bitaxe_power
    name: "Bitaxe energy"
    unique_id: bitaxe_energy
    unit_prefix: k
    round: 3
    method: left
```

Then add **Bitaxe energy** under *Settings > Dashboards > Energy > Individual devices*.

## Controls

These let automations and buttons pause, resume, restart or retune the miner:

```yaml
rest_command:
  bitaxe_pause:
    url: http://192.168.1.50/api/system/pause
    method: POST
  bitaxe_resume:
    url: http://192.168.1.50/api/system/resume
    method: POST
  bitaxe_restart:
    url: http://192.168.1.50/api/system/restart
    method: POST
  bitaxe_set_frequency:
    url: http://192.168.1.50/api/system
    method: PATCH
    content_type: "application/json"
    payload: '{"frequency": {{ frequency }}, "coreVoltage": {{ voltage }}}'
```

Changing the frequency or voltage this way is not covered by the payout lock, so you don't need to unlock
anything. Pool and payout settings can't be changed through Home Assistant while the lock is closed, which is
the point of the lock.

## Example: mine only on solar surplus

```yaml
automation:
  - alias: "Bitaxe: pause when there's no solar surplus"
    trigger:
      - platform: numeric_state
        entity_id: sensor.grid_export_power   # your own sensor
        below: 30
        for: "00:10:00"
    action:
      - service: rest_command.bitaxe_pause

  - alias: "Bitaxe: resume on solar surplus"
    trigger:
      - platform: numeric_state
        entity_id: sensor.grid_export_power
        above: 60
        for: "00:05:00"
    action:
      - service: rest_command.bitaxe_resume
```

## Example: tell me when a block is found

```yaml
automation:
  - alias: "Bitaxe: block found"
    trigger:
      - platform: state
        entity_id: binary_sensor.bitaxe_block_found
        to: "on"
    action:
      - service: notify.notify
        data:
          title: "Block found!"
          message: "Your Bitaxe found a Bitcoin block."
```

Lottup AxeOS can also send these alerts itself through ntfy or Telegram (see **Lottup settings > Alerts**), so
you'll still hear about it if Home Assistant is down.

## Why not MQTT?

MQTT would need a permanent client running on the miner, and the Bitaxe's ESP32 has little internal memory left
after mining, alerts, history and the rest. Reading the REST API every 30 seconds costs the miner almost
nothing and works with any Home Assistant install.
