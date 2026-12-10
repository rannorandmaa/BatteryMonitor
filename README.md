# Car battery monitor

ESP32-C3 firmware that watches a 12 V car battery and shows the results on a phone. The board wakes up, measures the battery voltage several times, logs it to its own flash memory and goes back into deep sleep. While it is awake it runs its own Wi-Fi network with a dashboard. No app, cloud service or internet connection is needed.

![Overview tab](docs/images/overview.png)

## Features

- **Voltage log.** By default the board stays awake for 60 s, takes a reading every 10 s, then sleeps for 10 minutes. Readings go to `voltages.csv` in LittleFS. The log rotates at 35% of the flash, so logging never stops for lack of space.
- **State of charge.** Estimated from the resting voltage of a flooded lead-acid battery. The battery counts as rested 2 h after the last charge.
- **Engine start capture.** A background task samples the ADC as fast as it can. It records the voltage before each crank, the lowest voltage during it, how long it stayed below the threshold and the voltage afterwards (`starts.csv`). A start that happens while the board sleeps is logged as *inferred* when charging is detected.
- **Drain while parked.** A least-squares fit over rested readings gives millivolts lost per day and the days left until the warning level. It needs at least 6 h and 12 readings.
- **Charging system check.** Shows the alternator voltage on the last drive, flags undercharging (below 13.4 V) and overcharging (above 14.8 V), and gives an experimental ripple estimate.
- **Daily summaries.** One row per day in `daily.csv`: min, max, average, lowest rested voltage, number of readings and number of starts.
- **Live view.** Min, max and average for every 5 ms, drawn as a chart over 5 s to 10 min. Use it to see cranking dips and load spikes. The board stays awake while the Live tab is open.
- **Settings in the browser.** Sleep and awake times, the reading interval, the low-voltage warning, the crank threshold, calibration against a multimeter, clock setting, clearing the logs and formatting the flash.

| Health | Live |
| --- | --- |
| ![Health tab](docs/images/health.png) | ![Live tab](docs/images/live.png) |

## Hardware

- ESP32-C3 Super Mini (4 MB flash, native USB). PlatformIO builds for the compatible `esp32-c3-devkitm-1` target.
- A 100 kΩ / 10 kΩ voltage divider (1% resistors) into **GPIO0 / ADC1_CH0**, plus a 100 nF capacitor from GPIO0 to GND.
- The status LED is on GPIO8 (active-low).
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
2. Create the Wi-Fi secrets file, which Git ignores:

   ```sh
   cp include/wifi_secrets.example.h include/wifi_secrets.h
   ```

   Set `AP_PASSWORD` to 8–63 characters. A shorter password stops the build.
3. Build and upload:

   ```sh
   pio run -t upload
   pio device monitor        # 115200 baud
   ```

   PlatformIO detects the serial port by itself. If it picks the wrong one, uncomment `upload_port` in `platformio.ini`.

| Environment | Purpose |
| --- | --- |
| `esp32-c3-devkitm-1` (default) | Normal firmware with the deep sleep cycle |
| `esp32-c3-nosleep` | Stays awake with Wi-Fi on, for bench testing (`pio run -e esp32-c3-nosleep -t upload`) |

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
| `starts.csv` | `timestamp_local,type,before_v,min_v,below_ms,after_v` |
| `daily.csv` | `date,min_v,max_v,avg_v,rested_min_v,readings,starts` |

The dashboard downloads each file. The voltage download joins the rotated file and the current one.

### HTTP API

| Method and path | Returns or does |
| --- | --- |
| `GET /api/status` | Current state, last reading, battery summary |
| `GET /api/health` | State of charge, drain, charging check |
| `GET /api/logs`, `/api/starts`, `/api/daily` | Recent rows from each CSV |
| `GET /api/live?since=<seq>` | Live min/max/avg buckets |
| `GET` / `POST /api/settings` | Read or change the monitoring settings |
| `POST /api/clock` | Set the clock |
| `POST /api/calibrate` | `actual=<volts>` or `reset=1` |
| `POST /api/logs/clear` | Delete all logs (`confirm=ERASE`) |
| `POST /api/format` | Format the flash (`confirm=FORMAT`) |

## Limitations

- **The clock is approximate.** There is no battery-backed RTC. After power loss, time resumes from the last checkpoint, so the time the board was unpowered is missing from the log.
- **Starts are only captured while the board is awake.** A start during deep sleep becomes an *inferred* row without crank data.
- **State of charge assumes a flooded lead-acid battery at about 25 °C.** AGM batteries and cold weather read differently.
- **The ripple estimate is experimental.**
- **Security is the Wi-Fi password.** Anyone who has it can read the logs, change the settings and erase the flash.
- **Watch the power bank.** Some power banks switch off at deep sleep currents. Check that yours stays on through several sleep cycles.

## Project layout

```text
src/main.cpp            firmware: sampling, logging, health, web server
include/web_ui.h        the dashboard (HTML, CSS and JS in one PROGMEM string)
include/wifi_secrets.example.h
platformio.ini          build environments
docs/images/            README screenshots
marketing/              Instagram story frames and video
```

## License

[MIT](LICENSE)
