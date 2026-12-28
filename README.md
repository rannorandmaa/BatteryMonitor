# Car battery monitor

ESP32-C3 firmware that watches a 12 V car battery and shows the results on a phone. The board wakes up, measures the battery voltage several times, logs it to its own flash memory and goes back into deep sleep. While it is awake it runs its own Wi-Fi network with a dashboard. No app, cloud service or internet connection is needed.

![Overview tab](docs/images/overview.png)

## Features

- **Voltage log.** By default the board stays awake for 60 s, takes a reading every 10 s, then sleeps for 10 minutes. Readings go to `voltages.csv` in LittleFS. The log rotates at 35% of the flash, so logging never stops for lack of space.
- **Battery type and capacity.** Choose AGM, EFB, standard flooded or lithium (LiFePO4) in Settings, and optionally the capacity in Ah from the battery label (for a label in Wh, divide by 12.8 for lithium: 51.2 Wh is 4 Ah). The type picks the state-of-charge table, the voltage that counts as charging, the normal charging range and the default warning and crank levels. The capacity adds a rough parked current in mA, Ah short of full, and the Home Assistant device model (for example "AGM 105 Ah").
- **State of charge.** Estimated from the resting voltage, using the table for the chosen battery type. The battery counts as rested 2 h after the last charge.
- **Engine start capture.** A background task samples the ADC as fast as it can. It records the voltage before each crank, the lowest voltage during it, how long it stayed below the threshold and the voltage afterwards (`starts.csv`). A start that happens while the board sleeps is logged as *inferred* when charging is detected. Charging that pauses for less than 5 min, as smart alternators do, is not a new start.
- **Cranking health.** Each captured start is scored 0 to 100 against this battery's own first 20 captured starts: how much deeper and longer the dip was, and how far short of the starting voltage it was 6 s later (unless charging had begun). A dip below the weak-crank level caps the score at 35. The verdict is the median of the last 5 scores: Good (70+), Weak (40-69) or Replace soon. Monthly averages of dip depth, lowest voltage and score show whether the battery is ageing. Set the date the battery was fitted in **Settings → Battery** (or press **New battery fitted today**): only starts since then count, and changing the date rebuilds the history from `starts.csv`. The date also gives the battery's age next to the typical life for its type (AGM 5-7 years, EFB 4-6, flooded 3-5, LiFePO4 8-10), with a warning when an old battery cranks weakly. Home Assistant gets **Cranking score**, **Cranking health**, **Battery fitted** and **Battery age** sensors.
- **State of health and replacement forecast.** Each month since the battery was fitted the board records the resting voltage 2 h after a drive of 20 min or more, and each parked period's drain. Two signs of ageing are scored from 100% (as new) to 0% (end of life): the resting voltage after a full charge (end: the voltage of 70% charge for the battery type) and the crank dip depth (end: 40% deeper than the first 20 starts). Health is the weaker of the two, and the forecast extends its monthly trend to 0%: "within about 6 months", "within about a year" or "not within a year". Once a month has a year-old counterpart, the trend compares the two, so winter doesn't count as ageing; before that the forecast is marked early and can't on its own say "within 6 months". Needs 3 months with 3 or more starts or full-charge rests. Home Assistant gets **State of health**, **Replacement forecast** and a **Replacement due** alert.
- **Drain while parked.** A least-squares fit over rested readings gives millivolts lost per day, the days left until the warning level and, with the capacity set, a rough current in mA (a car whose modules have gone to sleep usually draws 20 to 50 mA). It needs at least 6 h and 12 readings.
- **Drives.** Each charging period is logged as a drive (`trips.csv`): start, duration, highest and average charging voltage, and the resting voltage before it. The board stays awake while the engine runs (up to 3 h), so durations are accurate. A weekly summary warns when most drives are under 10 min and none reach 30 min, which usually means the battery is not getting recharged.
- **After parking.** Hourly average voltage for 48 h after each drive. It shows when the voltage levelled off and how fast it fell 3 to 8 h after parking. Faster than 8 mV/h suggests something kept the car awake, unless the voltage then levels off within about 12 h, as it does after a long drive; faster than 16 mV/h is reported after about 9 h. Cold nights also lower the voltage, so treat a single warning as a hint. Each parked period of 3 h or more is logged to `park.csv` (start, length, when it levelled off, the 3-8 h fall, asleep or awake, and the first 24 hourly averages); the Health tab lists them and draws the last 3 in grey behind the current one, so a change, such as after fitting an accessory, stands out.
- **Charging system check.** Shows the alternator voltage on the last drive, flags undercharging and overcharging from the highest reading of each drive (AGM 13.6 to 15.5 V, EFB 13.6 to 15.3 V, flooded 13.5 to 15.2 V, lithium 13.9 to 14.8 V; smart charging such as an Audi SQ7's runs at about 15.1 V in the cold), and gives an experimental ripple estimate.
- **Alerts.** Four problem sensors for Home Assistant, each with a reason a notification can show: low voltage (3 readings in a row below the warning level), weak crank (a captured start dipping below the weak-crank level, 8.8 V by default), parked drain (the car not going to sleep after parking, or drain twice the last parked period) and charging fault (a drive peak outside the normal range, or a lithium battery charging below 0 °C). Active alerts are also listed on the Overview tab.
- **Temperature correction (optional BME680).** With a BME680 sensor (for example the Pimoroni breakout) in the air near the battery, the board reads the air temperature with every reading and estimates the battery's own temperature by smoothing it over about 2 h, since a battery follows the air around it slowly. With it:
  - lead-acid resting voltages are read as at 25 °C (open-circuit voltage changes about 0.23 mV/°C per cell, 1.4 mV/°C for 12 V), for the state of charge, the parked drain fit and the full-charge rest history, so a cold night no longer looks like drain or ageing;
  - the charging limits move with temperature (about 18 mV/°C for 12 V lead-acid between 0 and 40 °C): the upper limit rises in the cold, as smart alternators charge higher, and both fall in the heat;
  - crank dips are compared at 25 °C once the board has learned this battery's own dip-against-temperature slope (after 10 captured starts spanning at least 10 °C), in the scores, the monthly trend and the state of health;
  - a lithium battery charging below 0 °C raises the charging alert, as that damages LiFePO4 cells.

  Each start's battery temperature is logged in `starts.csv`. Home Assistant gets **Battery temperature (estimate)** and **Air temperature** sensors. Without a sensor everything works as before, uncorrected. To calibrate the sensor, put a reference thermometer next to it for 15 minutes and enter its reading in **Settings → Temperature calibration**: the difference (up to ±15 °C) is saved and added to every reading.
- **Daily summaries.** One row per day in `daily.csv`: min, max, average, lowest rested voltage (leaving out engine starts and loads shorter than 1 h, such as the car waking up), number of readings and number of starts.
- **Live view.** Min, max and average for every 5 ms, drawn as a chart over 5 s to 10 min. Use it to see cranking dips and load spikes. The board stays awake while the Live tab is open.
- **Settings in the browser.** Battery type and capacity, sleep and awake times, the reading interval, the low-voltage warning, the crank threshold, calibration against a multimeter and a thermometer, clock setting, clearing the logs and formatting the flash.

| Health | Live |
| --- | --- |
| ![Health tab](docs/images/health.png) | ![Live tab](docs/images/live.png) |

## Hardware

- ESP32-C3 Super Mini (4 MB flash, native USB). PlatformIO builds for the compatible `esp32-c3-devkitm-1` target.
- A 100 kΩ / 10 kΩ voltage divider (1% resistors) into **GPIO0 / ADC1_CH0**, plus a 100 nF capacitor from GPIO0 to GND.
- The status LED is on GPIO8 (active-low).
- Optional: a BME680 temperature sensor on I2C, **SDA GPIO6, SCL GPIO7**, powered from 3V3 (address 0x76 or 0x77, found automatically). Mount it near the battery, out of the sun and away from the engine and the board itself. Only the temperature is used; the gas heater stays off so it doesn't warm the sensor.
- Power the board from a USB power bank that stays on at low current. Do not power it from the divider.

```text
Battery + -- fuse -- 100k --+-- GPIO0
                            |
                           10k   (100 nF in parallel)
                            |
Battery - ------------------+-- ESP32 GND
```

> [!WARNING]
> The divider alone is **not** automotive input protection. A car's electrical system produces transients far above the battery voltage. Add proper transient and reverse-polarity protection before connecting to a vehicle. Never connect battery positive directly to a GPIO, 3V3 or USB pin. Test with a current-limited bench supply first.

The divider scales 14.4 V down to about 1.31 V at the ADC, well inside the calibrated range of the ESP32-C3 at 11 dB attenuation. If a sample comes close to saturating the ADC, the firmware stops logging rather than storing a wrong value. The divider draws about 110 µA continuously.

## Build and flash

1. Install [PlatformIO](https://platformio.org/) (the VS Code extension or the CLI).
2. Optional: create the secrets file, which Git ignores, to give the board its first network settings:

   ```sh
   cp include/wifi_secrets.example.h include/wifi_secrets.h
   ```

   On first boot the board saves these values. After that they are changed in **Settings → Connections** and survive firmware updates. Without the file, the board Wi-Fi password is `batterymonitor`; change it in Settings.
3. Build and upload:

   ```sh
   pio run -t upload
   pio device monitor        # 115200 baud
   ```

   PlatformIO detects the serial port by itself. If it picks the wrong one, uncomment `upload_port` in `platformio.ini`.

There is one build. Deep sleep is a setting: turn off **Deep sleep between checks** in **Settings → Monitoring** to keep the board awake with Wi-Fi on, for bench testing or for power banks that switch off at low current.

To set up a new board without building, flash `firmware-full.bin` from a [release](https://github.com/rannorandmaa/BatteryMonitor/releases) at address 0x0, for example with `esptool.py --chip esp32c3 write_flash 0x0 firmware-full.bin` or the [web flasher](https://espressif.github.io/esptool-js/).

Do not run `uploadfs`. The web page is compiled into the firmware, and `uploadfs` would overwrite the log filesystem.

## First use

1. Join the Wi-Fi network **CarBatteryMonitor** with your password and open **http://192.168.4.1**. Use plain HTTP, and choose to stay connected if your phone warns that there is no internet.
2. On a new board, go to **Settings → Format flash**.
3. **Settings → Set clock from this device** saves your phone's time to the board. You only need to do this once. The clock is checkpointed to NVS and restored automatically after power loss.
4. Optionally, measure the battery with a multimeter and enter the reading under **Settings → Calibration**.

Logging starts once the battery voltage is above 1.0 V and the clock and filesystem are ready. At 1.0 V or below the board stays awake, flashes the LED and logs nothing.

Wi-Fi is available only while the board is awake. After each wake you may need to rejoin the network.

## Serial commands

Commands are case-sensitive and end with a newline. Press RESET to wake the board first.

| Command | Action |
| --- | --- |
| `SETTIME <unix seconds>` | Set and save the clock (UTC Unix time) |
| `DUMP` | Print the voltage log between `BEGIN CSV` and `END CSV` |
| `FORMAT ERASE` | Erase all logs and format the flash |
| `HELP` | List the commands and the current cycle |

## Data

All timestamps are in Europe/Tallinn local time with an explicit UTC offset (`+02:00` in winter, `+03:00` in summer).

| File | Columns |
| --- | --- |
| `voltages.csv` (plus `voltages.1.csv` after rotation) | `timestamp_local,voltage_v` |
| `starts.csv` | `timestamp_local,type,before_v,min_v,below_ms,after_v,battery_temp_c` (temperature empty without a sensor; files from before 1.10 get the column added, empty) |
| `trips.csv` | `timestamp_local,type,minutes,peak_v,avg_v,before_v` (type is `drive`, or `charger` for charging over 4 h) |
| `daily.csv` | `date,min_v,max_v,avg_v,rested_min_v,readings,starts` |
| `park.csv` | `parked_local,parked_h,settled_h,early_mv_h,verdict,start_v,lowest_v,hourly_v` (`hourly_v`: the first 24 hourly averages, `;`-separated) |

The dashboard downloads each file. The voltage download joins the rotated file and the current one.

### HTTP API

| Method and path | Returns or does |
| --- | --- |
| `GET /api/status` | Current state, last reading, battery summary |
| `GET /api/health` | State of charge, drain, charging check, drives, parking, cranking health, state of health |
| `GET /api/logs`, `/api/starts`, `/api/daily`, `/api/trips`, `/api/park` | Recent rows from each CSV |
| `GET /api/live?since=<seq>` | Live min/max/avg buckets |
| `GET` / `POST /api/settings` | Read or change the monitoring settings |
| `POST /api/clock` | Set the clock |
| `POST /api/calibrate` | `actual=<volts>` or `reset=1` |
| `POST /api/calibrate-temp` | `actual=<°C from a reference thermometer>` or `reset=1` |
| `POST /api/crank/reset` | Record a new battery fitted today |
| `POST /api/logs/clear` | Delete all logs (`confirm=ERASE`) |
| `POST /api/format` | Format the flash (`confirm=FORMAT`) |

## Home Assistant (MQTT)

Leave a phone in the car with its hotspot on and the board joins it while it is awake. It keeps its own `CarBatteryMonitor` access point running as well. Once it is online it:

- sets its clock from the internet, so you no longer need **Set clock from this device**;
- publishes the latest reading to MQTT with Home Assistant discovery. The entities appear under a **Car battery** device: voltage, state, state of charge, drive-peak charging voltage, parked drain, today's lowest and highest voltage, starts today, and details of the last start.

Set the hotspot and MQTT server in **Settings → Connections** (or, before the first flash, in `include/wifi_secrets.h`). The phone uses mobile data, so the broker must be reachable from the internet: forward a TLS port to Mosquitto on Home Assistant, or bridge a cloud broker into it. Use `MQTT_TLS 1`; add `MQTT_CA_CERT` so the board also checks the server certificate.

### Phone notifications

Each board publishes five alert sensors, such as `binary_sensor.audi_sq7_battery_alert_low_voltage`, plus `alert_weak_crank`, `alert_parked_drain`, `alert_charging` and `alert_replace`. A sensor stays on while its cause lasts, and its `detail` attribute holds the reason, for example "Low voltage: 11.85 V". An automation that notifies when one turns on therefore sends one message per problem, not one per reading:

```yaml
alias: Car battery alerts
mode: parallel
triggers:
  - trigger: state
    entity_id:
      - binary_sensor.audi_sq7_battery_alert_low_voltage
      - binary_sensor.audi_sq7_battery_alert_weak_crank
      - binary_sensor.audi_sq7_battery_alert_parked_drain
      - binary_sensor.audi_sq7_battery_alert_charging
      - binary_sensor.audi_sq7_battery_alert_replace
    to: "on"
actions:
  - action: notify.mobile_app_your_phone
    data:
      title: "{{ trigger.to_state.name }}"
      message: "{{ trigger.to_state.attributes.detail }}"
```

Add each board's five sensors to the list, and use your phone's `notify.mobile_app_…` action. The **Alerts** sensor sums up all active alerts in one text, for a dashboard.

State is retained on `car_battery/<id>/state`, so Home Assistant keeps the last values while the board sleeps. The **Awake** entity shows when it is online, which is about 1 minute in every 11 with the default settings. If the hotspot is missing, the board tries for 20 s and then again every 2 minutes.

## Several cars

Give each board its car's name in **Settings → Connections → Car name**, for example "Audi SQ7". The name then shows up in a few places:

- **Board Wi-Fi:** `CarBatteryMonitor-audi-sq7`, so boards parked side by side are easy to tell apart.
- **Dashboard:** the header and the browser tab.
- **Downloads:** files like `audi-sq7-voltages.csv` and `audi-sq7-trips.csv`.
- **Phone hotspot or home Wi-Fi:** the board appears as `battery-audi-sq7` and opens at **http://battery-audi-sq7.local**, so you don't need its IP address. Windows, macOS, iPhone and Linux resolve `.local` names; on Android it depends on the phone, so the IP (in **Settings → Network**) is the fallback. With deep sleep on, the board answers only while it is awake.
- **Home Assistant:** each board is its own device, "Audi SQ7 battery", with entities such as `sensor.audi_sq7_battery_voltage`. The MQTT state carries `"car": "Audi SQ7"`, and topics use the board's hardware ID (`car_battery/car_battery_a1b2c3/state`), so they stay the same if you rename the car.

Name the car before Home Assistant first sees the board: Home Assistant keeps the entity IDs it created first and only updates the device name. (Before v1.6.0 the board asked for car-named IDs in a way current Home Assistant ignores, so entities created by older firmware are named `car_battery_…`.) Accented letters become plain ones in the Wi-Fi name and file names (Škoda becomes `skoda`). To name a board before its first boot, set `CAR_NAME` in `include/wifi_secrets.h`.

## Firmware updates

Release builds update themselves from this repository's [GitHub releases](https://github.com/rannorandmaa/BatteryMonitor/releases). While the phone hotspot gives internet, the board checks every 6 hours; change the interval (1 hour to 1 week) in **Settings → Firmware**. When a newer version is out, it installs `firmware.bin` once the car is parked and restarts. Logs, settings and network settings are kept. The download is checked against the GitHub root certificates in `include/github_roots.h`, and the board verifies the image before it switches to it.

**Settings → Firmware** shows the installed version and the latest release. It has buttons to check or install now, and a switch for automatic updates. Without internet, upload `firmware.bin` from a release under **Install from a file**.

Builds made locally are versioned `dev` and never update themselves, so they don't overwrite firmware you are testing. Install a release from Settings to switch a board to automatic updates.

### Publishing a release

Push a version tag. The **Release firmware** workflow builds it and publishes a GitHub release with `firmware.bin` (for updates), `firmware-full.bin` (for flashing a new board at 0x0) and `SHA256SUMS.txt`:

```sh
git tag v1.1.0
git push origin v1.1.0
```

Tags like `v1.1.0-beta` become pre-releases, which boards ignore. Releases are built without `wifi_secrets.h`, so they contain no passwords. If GitHub changes its certificate provider, regenerate the roots with `python tools/make_github_roots.py`.

## Demo page

`demo/index.html` is the board's dashboard running on sample data, with no hardware needed: a rested AGM battery, recent engine starts, 90 days of history, a live view that replays an engine start every 45 s, and connected hotspot and MQTT. It is a single file with no dependencies, so any static web server can host it. Rebuild it after changing the dashboard with `python tools/make_demo.py`; the sample data comes from `tools/demo_board.js`.

## Limitations

- **The clock is approximate.** There is no battery-backed RTC. After power loss, time resumes from the last checkpoint, so the time the board was unpowered is missing from the log.
- **Starts are only captured while the board is awake.** A start during deep sleep becomes an *inferred* row without crank data.
- **State of charge and the mA estimate come from voltage only.** The board does not measure current. The tables are for 25 °C; without a temperature sensor cold weather reads lower. The battery temperature is an estimate from the air near it, so a battery warmed by a long drive reads a few degrees off for a while. Lithium (LiFePO4) voltage hardly changes between about 20 and 90% charge, so its state of charge is rough and its drain is not turned into mA or days left.
- **Small batteries: mind the board's own draw.** With the default timing (awake 60 s of every 11 min) the board uses very roughly 8 mA on average, about 0.2 Ah a day. That is little for a car battery but about 5% a day of a 4 Ah motorcycle battery. On a motorcycle, power the board from a power bank, or keep deep sleep on and use long sleeps and short awake times (for example 60 min and 20 s).
- **The ripple estimate is experimental.**
- **Cranking scores are temperature-corrected only with a sensor,** and only once the slope is learned. Without one, cold mornings deepen dips, so compare the same months year to year. Starts logged before the sensor was fitted have no temperature and stay uncorrected.
- **Security is the Wi-Fi password.** Anyone who has it can read the logs, change the settings, erase the flash and install firmware from a file. Change the default password.
- **A bad release can stop a board.** There is no automatic rollback. If an update fails to start, flash `firmware-full.bin` over USB.
- **Watch the power bank.** Some power banks switch off at deep sleep currents. Check that yours stays on through several sleep cycles.

## Project layout

```text
src/main.cpp            firmware: sampling, logging, health, web server
include/web_ui.h        the dashboard (HTML, CSS and JS), gzipped into the firmware at build time
tools/build_web_ui.py   build step: gzips the dashboard, fails if the image won't fit its partition
include/github_roots.h  root certificates for updates (tools/make_github_roots.py)
include/wifi_secrets.example.h  optional first-boot network settings
tools/                  demo page and certificate generators
demo/index.html         the dashboard on sample data
.github/workflows/      CI build, and releases from version tags
platformio.ini          build settings
docs/images/            README screenshots
marketing/              Instagram story frames and video
```

## License

[MIT](LICENSE)
