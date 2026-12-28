#include <Arduino.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <WebServer.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <HTTPUpdate.h>
#include <ESPmDNS.h>
#include <Update.h>
#include <Wire.h>
#include <PubSubClient.h>
#include "web_ui_gz.h"  // include/web_ui.h, gzipped at build time by tools/build_web_ui.py
#include "github_roots.h"
// Optional: first-boot defaults for the network settings, which then live in NVS and are
// changed in Settings. Release builds have none, so their binaries carry no passwords.
#define DEFAULT_AP_PASSWORD "batterymonitor"
#if __has_include("wifi_secrets.h")
#include "wifi_secrets.h"
#define SEED_AP_PASSWORD AP_PASSWORD
#else
#define SEED_AP_PASSWORD DEFAULT_AP_PASSWORD
#endif
#include <driver/gpio.h>
#include <esp_littlefs.h>
#include <esp_sleep.h>
#include <esp_sntp.h>
#include <freertos/queue.h>
#include <nvs.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <ctime>


// Release version and update source. CI sets FIRMWARE_VERSION from the release tag;
// local builds are "dev" and never update themselves.
#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "dev"
#endif
#ifndef GITHUB_REPO
#define GITHUB_REPO "rannorandmaa/BatteryMonitor"
#endif

// First-boot defaults for the phone hotspot and MQTT broker (see wifi_secrets.example.h).
#ifndef HOTSPOT_SSID
#define HOTSPOT_SSID ""
#endif
#ifndef HOTSPOT_PASSWORD
#define HOTSPOT_PASSWORD ""
#endif
#ifndef MQTT_HOST
#define MQTT_HOST ""
#endif
#ifndef MQTT_PORT
#define MQTT_PORT 1883
#endif
#ifndef MQTT_USER
#define MQTT_USER ""
#endif
#ifndef MQTT_PASSWORD
#define MQTT_PASSWORD ""
#endif
#ifndef MQTT_TLS
#define MQTT_TLS 0
#endif
#ifndef CAR_NAME
#define CAR_NAME ""
#endif
#ifndef MQTT_BASE_TOPIC
#define MQTT_BASE_TOPIC "car_battery"
#endif

namespace {
// Deep sleep between cycles (normal use), or stay awake with Wi-Fi on for the sleep
// length instead (keeps power banks switched on). A setting, NVS key "sleep".
bool deepSleepEnabled = true;
constexpr uint8_t BATTERY_PIN = 0;
constexpr uint8_t STATUS_LED_PIN = 8;
constexpr float TOP_RESISTOR_OHMS = 100000.0f;
constexpr float BOTTOM_RESISTOR_OHMS = 10000.0f;
constexpr float DIVIDER_RATIO = (TOP_RESISTOR_OHMS + BOTTOM_RESISTOR_OHMS) / BOTTOM_RESISTOR_OHMS;
constexpr float MIN_MONITORING_VOLTAGE = 1.0f;
constexpr uint32_t ADC_CLIP_MV = 2450;
// Fast sampler: reads the ADC as fast as possible and keeps min/max/avg per 5 ms step.
// It feeds the Live tab and the automatic crank capture.
constexpr uint32_t LIVE_BUCKET_US = 5000;
constexpr uint32_t LIVE_BUCKET_MS = LIVE_BUCKET_US / 1000;
constexpr uint32_t LIVE_BUCKET_COUNT = 2048;            // ~10 s kept on the board
constexpr uint32_t LIVE_MAX_BUCKETS_PER_RESPONSE = 600; // ~3 s per poll
constexpr uint32_t LIVE_TIMEOUT_MS = 5000;              // live ends 5 s after the last poll
constexpr uint32_t CLOCK_CHECKPOINT_INTERVAL_MS = 60000;
constexpr time_t MIN_TIMESTAMP = 1704067200; // 2024-01-01 UTC
// Battery health.
// Battery types, a setting (NVS keys "btype" and "bah"). Each has its resting voltage at
// 0, 10 ... 100% charge (about 25 °C), the voltage that means the engine or a charger is on,
// the drive-peak range of a healthy charging system and default warning and crank levels.
// Smart energy management raises the voltage in the cold (an Audi SQ7 with AGM logged about
// 15.1 V in December) and can drop it to about 13 V once the battery is full, so the verdict
// uses the highest reading of each drive.
// Lithium (LiFePO4, 4 cells) rests at 13.0-13.4 V for most of its charge, so its state of charge
// is rough, charging is only recognised from 13.7 V, and drain is not turned into mA or days.
struct BatteryProfile {
  const char *key;
  const char *label;
  float restV[11];
  float chargingV;   // at or above: engine running or charger on
  float chargeLow;   // drive peak below this: undercharging
  float chargeHigh;  // drive peak above this: overcharging
  uint16_t warnMv;   // default low-voltage warning
  uint16_t crankMv;  // default crank threshold
  uint16_t weakMv;   // default weak-crank alert level: lowest voltage of a start below this
  bool flat;
  uint8_t lifeMin, lifeMax;  // typical service life, years         // voltage hardly moves with charge: no mA or days estimates
};
constexpr BatteryProfile BATTERY_PROFILES[] = {
    {"agm", "AGM", {11.80f, 11.95f, 12.05f, 12.15f, 12.25f, 12.35f, 12.45f, 12.55f, 12.65f, 12.75f, 12.85f},
     13.2f, 13.6f, 15.5f, 12000, 11500, 8800, false, 5, 7},
    {"efb", "EFB", {11.90f, 12.00f, 12.10f, 12.18f, 12.26f, 12.34f, 12.42f, 12.50f, 12.58f, 12.65f, 12.72f},
     13.2f, 13.6f, 15.3f, 12000, 11500, 8800, false, 4, 6},
    {"flooded", "Standard (flooded)",
     {11.89f, 11.98f, 12.06f, 12.15f, 12.24f, 12.32f, 12.40f, 12.48f, 12.55f, 12.62f, 12.68f},
     13.2f, 13.5f, 15.2f, 12000, 11500, 8800, false, 3, 5},
    {"lifepo4", "Lithium (LiFePO4)",
     {10.00f, 12.00f, 12.80f, 12.90f, 13.00f, 13.05f, 13.10f, 13.20f, 13.30f, 13.40f, 13.60f},
     13.7f, 13.9f, 14.8f, 12800, 12000, 10500, true, 8, 10},
};
constexpr uint8_t BATTERY_PROFILE_COUNT = sizeof(BATTERY_PROFILES) / sizeof(BATTERY_PROFILES[0]);
constexpr uint16_t CAPACITY_MIN_AH = 2;
constexpr uint16_t CAPACITY_MAX_AH = 250;
uint8_t batteryType = 0;     // index into BATTERY_PROFILES; AGM by default
uint16_t batteryAh = 0;      // 0 = not set
uint16_t weakCrankMv = 8800; // weak-crank alert level, NVS key "weakmv"
uint32_t batteryFitted = 0;  // date fitted as YYYYMMDD, 0 = unknown; NVS key "bfit"
int16_t tempOffsetDeci = 0;  // temperature sensor correction, 0.1 °C; NVS key "toff"
constexpr int16_t TEMP_OFFSET_MAX_DECI = 150;  // ±15 °C

// Days since 1970-01-01 for a calendar date (Howard Hinnant's algorithm).
int32_t daysFromCivil(int y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int32_t>(doe) - 719468;
}

int32_t daysOf(uint32_t yyyymmdd) {
  return daysFromCivil(static_cast<int>(yyyymmdd / 10000), yyyymmdd / 100 % 100, yyyymmdd % 100);
}

// A real calendar date from 2000 to 2099, as YYYYMMDD.
bool validDate(uint32_t date) {
  const unsigned y = date / 10000, m = date / 100 % 100, d = date % 100;
  if (y < 2000 || y > 2099 || m < 1 || m > 12 || d < 1) {
    return false;
  }
  const int32_t monthDays = daysFromCivil(m == 12 ? y + 1 : y, m == 12 ? 1 : m + 1, 1) - daysFromCivil(y, m, 1);
  return static_cast<int32_t>(d) <= monthDays;
}

// "2024-05-10" -> 20240510; 0 if it is not a valid date.
uint32_t parseDate(const char *text) {
  unsigned y = 0, m = 0, d = 0;
  char tail = 0;
  if (strlen(text) != 10 || sscanf(text, "%4u-%2u-%2u%c", &y, &m, &d, &tail) != 3) {
    return 0;
  }
  const uint32_t date = y * 10000 + m * 100 + d;
  return validDate(date) ? date : 0;
}

String formatDate(uint32_t date) {
  char text[12];
  snprintf(text, sizeof(text), "%04u-%02u-%02u", static_cast<unsigned>(date / 10000),
           static_cast<unsigned>(date / 100 % 100), static_cast<unsigned>(date % 100));
  return text;
}

// Today's local date as YYYYMMDD, 0 without a clock.
uint32_t todayDate();
const BatteryProfile &batteryProfile() { return BATTERY_PROFILES[batteryType]; }
constexpr time_t REST_SECONDS = 2 * 3600;      // after charging, voltage settles for ~2 h
constexpr float CHARGING_HYSTERESIS_V = 0.1f;  // smart charging holds about 13.2 V, right at the limit
constexpr float REST_LOAD_DROP_V = 0.08f;      // this far below the resting level: a load, not rest...
constexpr time_t REST_LOAD_MAX_S = 3600;       // ...unless it lasts this long: the new resting level
constexpr uint32_t CRANK_MARGIN_MV = 300;      // a dip must start this far above the threshold
constexpr uint32_t CRANK_END_MS = 300;         // dip over after this long above the threshold
constexpr uint32_t CRANK_AFTER_MS = 6000;      // "after" voltage measured this long after the dip;
                                               // the SQ7 starts charging about 4 s after the crank
constexpr uint32_t CRANK_MAX_MS = 15000;       // longer dips are a flat battery, not a crank
constexpr uint32_t CAPTURED_START_WINDOW_MS = 120000;
constexpr float DRAIN_MIN_HOURS = 6.0f;
constexpr uint32_t DRAIN_MIN_POINTS = 12;
constexpr float LOG_ROTATE_FRACTION = 0.35f;   // voltages.csv rotates at 35% of the flash
// Files.
constexpr char CSV_PATH[] = "/voltages.csv";
constexpr char CSV_VFS_PATH[] = "/littlefs/voltages.csv";
constexpr char OLD_CSV_PATH[] = "/voltages.1.csv";
constexpr char OLD_CSV_VFS_PATH[] = "/littlefs/voltages.1.csv";
constexpr char CSV_HEADER[] = "timestamp_local,voltage_v\n";
constexpr char STARTS_PATH[] = "/starts.csv";
constexpr char STARTS_VFS_PATH[] = "/littlefs/starts.csv";
constexpr char STARTS_HEADER[] = "timestamp_local,type,before_v,min_v,below_ms,after_v,battery_temp_c\n";
constexpr char STARTS_HEADER_V1[] = "timestamp_local,type,before_v,min_v,below_ms,after_v\n";  // before 1.10
constexpr char DAILY_PATH[] = "/daily.csv";
constexpr char DAILY_VFS_PATH[] = "/littlefs/daily.csv";
constexpr char DAILY_HEADER[] = "date,min_v,max_v,avg_v,rested_min_v,readings,starts\n";
constexpr char TRIPS_PATH[] = "/trips.csv";
constexpr char TRIPS_VFS_PATH[] = "/littlefs/trips.csv";
constexpr char TRIPS_HEADER[] = "timestamp_local,type,minutes,peak_v,avg_v,before_v\n";
constexpr char PARK_PATH[] = "/park.csv";
constexpr char PARK_VFS_PATH[] = "/littlefs/park.csv";
// One row per parked period of 3 h or more: hourly_v holds the first 24 hourly averages, ';'-separated.
constexpr char PARK_HEADER[] = "parked_local,parked_h,settled_h,early_mv_h,verdict,start_v,lowest_v,hourly_v\n";
constexpr char UTC_BACKUP_VFS_PATH[] = "/littlefs/voltages-utc.csv";
constexpr char AP_PREFIX[] = "CarBatteryMonitor";
constexpr char TIMEZONE_NAME[] = "Europe/Tallinn";
constexpr char TIMEZONE_RULES[] = "EET-2EEST,M3.5.0/3,M10.5.0/4";

// ---- settings (NVS key "cfg") ----
struct Config {
  uint32_t magic;
  uint16_t sleepSeconds;
  uint16_t awakeSeconds;
  uint16_t measureSeconds;
  uint16_t lowWarnMv;
  uint16_t crankMv;
  uint32_t calibrationPpm;  // 1000000 = 1.000
};
constexpr uint32_t CONFIG_MAGIC = 0xC0F16001;
constexpr Config DEFAULT_CONFIG = {CONFIG_MAGIC, 600, 60, 10, 12000, 11500, 1000000};
struct Range {
  uint32_t min;
  uint32_t max;
};
constexpr Range SLEEP_RANGE = {60, 3600};
constexpr Range AWAKE_RANGE = {20, 600};
constexpr Range MEASURE_RANGE = {5, 60};
constexpr Range LOW_WARN_RANGE = {11000, 13200};
constexpr Range CRANK_RANGE = {8000, 12500};
constexpr Range WEAK_CRANK_RANGE = {6000, 11500};
constexpr Range CALIBRATION_RANGE = {800000, 1200000};
Config config = DEFAULT_CONFIG;
volatile float voltageScale = DIVIDER_RATIO;      // read by the sampler task
std::atomic<uint32_t> crankThresholdMv{11500};    // read by the sampler task

// ---- battery health (RTC memory survives deep sleep; NVS key "health" survives power loss) ----
struct HealthState {
  uint32_t magic;
  int64_t lastChargeEpoch;  // last reading at charging voltage; 0 = unknown
  bool charging;
  float lastRestVoltage;
  // parked drain: least squares over rested readings, t in hours from drainStartEpoch
  int64_t drainStartEpoch;
  uint32_t drainPoints;
  double sumT, sumV, sumTT, sumTV;  // V stored as (voltage - 12)
  float drainLastT;
  float previousDrain;              // V/day of the previous parked period, NAN if none
  // charging system
  float chargeVoltage;              // highest charging reading of the current or last drive, NAN if none
  float rippleMv;                   // 5 ms peak-to-peak while charging, NAN if none
  float noiseMv;                    // 5 ms peak-to-peak at rest (ADC noise floor), NAN if none
  // today
  int32_t dayKey;                   // YYYYMMDD local
  float dayMin, dayMax, dayRestMin; // NAN when unset
  double daySum;
  uint32_t dayCount;
  uint16_t dayStarts;
};
constexpr uint32_t HEALTH_MAGIC = 0x4EA17002;
RTC_DATA_ATTR HealthState health = {};

// ---- drives and the parked period (RTC memory; NVS key "trips") ----
constexpr uint32_t TRIPS_MAGIC = 0x7219A001;
constexpr int TRIP_HISTORY = 32;                 // recent drives kept for the weekly summary
constexpr int PARK_HOURS = 48;                   // hourly profile after parking
constexpr time_t TRIP_END_S = 300;               // not charging this long: the drive is over
                                                 // (start-stop pauses are shorter)
constexpr time_t TRIP_HOLD_MAX_S = 3 * 3600;     // stay awake through drives up to this long
constexpr time_t CHARGER_S = 4 * 3600;           // charging longer: a battery charger, not a drive
constexpr uint32_t SHORT_TRIP_MIN = 10;          // drives under this barely recharge the start
constexpr float PARK_AWAKE_MV_H = 8.0f;          // falling faster 3-8 h after parking: car not asleep
constexpr float PARK_STEEP_MV_H = 16.0f;         // falling this fast: not asleep, no need to wait
constexpr int PARK_LEVEL_FIRST_H = 6;            // between the two, a voltage that levels off in these
constexpr int PARK_LEVEL_LAST_H = 12;            // hours was surface charge fading after a long drive
constexpr float PARK_SETTLED_MV_H = 3.0f;        // hourly fall below this: voltage has levelled off
struct TripRecord {
  int64_t start;
  uint16_t minutes;
  bool charger;
};
struct TripState {
  uint32_t magic;
  bool open;                        // a drive is in progress
  int64_t start, lastCharge;
  float peak, before;
  double sum;
  uint32_t count;
  TripRecord recent[TRIP_HISTORY];  // ring buffer
  uint8_t recentCount, recentNext;
  int64_t parkStart;                // when the last drive ended; 0 = none
  float hourSum[PARK_HOURS];
  uint16_t hourCount[PARK_HOURS];
  float prevSettledH, prevEarlyMvH; // the previous parked period, NAN if unknown
};
RTC_DATA_ATTR TripState trips = {};
RTC_DATA_ATTR bool clockWasSet = false;

bool filesystemReady = false;
bool loggingFailed = false;
bool cycleActive = false;
bool voltageChecked = false;
bool voltagePresent = false;
bool storeReady = false;
bool wifiReady = false;
bool simulatedSleepActive = false;
float lastVoltage = 0.0f;
WebServer webServer(80);
nvs_handle_t store = 0;
uint32_t lastClockSaveMs = 0;
uint32_t cycleStartedMs = 0;
uint32_t lastMeasurementMs = 0;
uint32_t lastVoltageMs = 0;
uint32_t simulatedSleepStartedMs = 0;
uint32_t lastCapturedStartMs = 0;
bool capturedStartSeen = false;
char command[64];
size_t commandLength = 0;
bool commandOverflow = false;

uint32_t sleepMs() { return config.sleepSeconds * 1000UL; }
uint32_t awakeMs() { return config.awakeSeconds * 1000UL; }
uint32_t measureMs() { return config.measureSeconds * 1000UL; }

// ---- fast sampler ----
struct LiveBucket {
  uint16_t minMv;  // battery millivolts
  uint16_t maxMv;
  uint16_t avgMv;
  bool clipped;
};
struct CrankEvent {
  uint32_t startedAgoMs;
  uint16_t beforeMv;
  uint16_t minMv;
  uint32_t belowMs;
  uint16_t afterMv;
};
LiveBucket liveBuckets[LIVE_BUCKET_COUNT];
std::atomic<uint32_t> liveSeq{0};        // total buckets written
std::atomic<uint32_t> liveSampleRate{0}; // ADC readings per second
std::atomic<uint32_t> ripplePpMv{0};     // average 5 ms peak-to-peak over the last second
std::atomic<bool> crankBusy{false};      // a dip is being measured; its event is not queued yet
volatile uint32_t liveLastRequestMs = 0;
volatile bool liveRequested = false;
TaskHandle_t samplerTask = nullptr;
QueueHandle_t crankQueue = nullptr;

bool clockReady() {
  return clockWasSet && time(nullptr) >= MIN_TIMESTAMP;
}

uint32_t todayDate() {
  const time_t now = time(nullptr);
  struct tm local{};
  if (!clockReady() || localtime_r(&now, &local) == nullptr) {
    return 0;
  }
  return (local.tm_year + 1900) * 10000 + (local.tm_mon + 1) * 100 + local.tm_mday;
}

bool liveActive() {
  return liveRequested && millis() - liveLastRequestMs < LIVE_TIMEOUT_MS;
}

uint16_t toBatteryMv(float adcMv) {
  const float mv = adcMv * voltageScale + 0.5f;
  return mv >= 65535.0f ? 65535 : static_cast<uint16_t>(mv);
}

// Watches 5 ms steps for a crank: a dip below the threshold from a voltage
// clearly above it. Runs inside the sampler task; finished events go to a queue.
class CrankDetector {
 public:
  void step(uint32_t seq, const LiveBucket &bucket) {
    const uint32_t threshold = crankThresholdMv.load();
    switch (phase_) {
      case Phase::Idle:
        if (baselineValid_ && bucket.minMv < threshold && baseline_ > threshold + CRANK_MARGIN_MV) {
          phase_ = Phase::Dip;
          crankBusy.store(true);
          startSeq_ = lastBelowSeq_ = seq;
          beforeMv_ = static_cast<uint16_t>(baseline_);
          minMv_ = bucket.minMv;
          return;
        }
        // ~0.6 s moving baseline of the average voltage
        baseline_ = baselineValid_ ? baseline_ + (bucket.avgMv - baseline_) / 128.0f : bucket.avgMv;
        baselineValid_ = true;
        return;
      case Phase::Dip:
        if (bucket.minMv < minMv_) {
          minMv_ = bucket.minMv;
        }
        if (bucket.minMv < threshold) {
          lastBelowSeq_ = seq;
        }
        if ((seq - startSeq_) * LIVE_BUCKET_MS > CRANK_MAX_MS) {
          reset();  // stayed low: flat battery or heavy load, not a crank
        } else if ((seq - lastBelowSeq_) * LIVE_BUCKET_MS >= CRANK_END_MS) {
          phase_ = Phase::After;
          afterSum_ = 0;
          afterCount_ = 0;
        }
        return;
      case Phase::After: {
        const uint32_t since = (seq - lastBelowSeq_) * LIVE_BUCKET_MS;
        if (since >= CRANK_AFTER_MS - 500) {
          afterSum_ += bucket.avgMv;
          ++afterCount_;
        }
        if (since >= CRANK_AFTER_MS) {
          CrankEvent event{};
          event.startedAgoMs = (seq - startSeq_) * LIVE_BUCKET_MS;
          event.beforeMv = beforeMv_;
          event.minMv = minMv_;
          event.belowMs = (lastBelowSeq_ - startSeq_ + 1) * LIVE_BUCKET_MS;
          event.afterMv = static_cast<uint16_t>(afterSum_ / (afterCount_ ? afterCount_ : 1));
          if (crankQueue != nullptr) {
            xQueueSend(crankQueue, &event, 0);
          }
          reset();
        }
        return;
      }
    }
  }
  void reset() {
    phase_ = Phase::Idle;
    crankBusy.store(false);
    baselineValid_ = false;
  }

 private:
  enum class Phase { Idle, Dip, After };
  Phase phase_ = Phase::Idle;
  bool baselineValid_ = false;
  float baseline_ = 0;
  uint32_t startSeq_ = 0;
  uint32_t lastBelowSeq_ = 0;
  uint16_t beforeMv_ = 0;
  uint16_t minMv_ = 0;
  uint32_t afterSum_ = 0;
  uint32_t afterCount_ = 0;
};

// Runs at idle priority whenever the board is awake, so it uses all spare CPU
// time while the Wi-Fi stack, the web server and normal logging preempt it.
void samplerTaskMain(void *) {
  CrankDetector crank;
  uint32_t rateStartMs = millis();
  uint32_t rateSamples = 0;
  uint32_t rippleSum = 0;
  uint32_t rippleCount = 0;
  uint32_t bucketEndUs = micros() + LIVE_BUCKET_US;
  for (;;) {
    uint32_t minMv = UINT32_MAX;
    uint32_t maxMv = 0;
    uint32_t sumMv = 0;
    uint32_t count = 0;
    bool clipped = false;
    do {
      const uint32_t mv = analogReadMilliVolts(BATTERY_PIN);
      if (mv >= ADC_CLIP_MV) {
        clipped = true;
      }
      if (mv < minMv) {
        minMv = mv;
      }
      if (mv > maxMv) {
        maxMv = mv;
      }
      sumMv += mv;
      ++count;
    } while (static_cast<int32_t>(micros() - bucketEndUs) < 0);

    const uint32_t seq = liveSeq.load(std::memory_order_relaxed);
    LiveBucket &bucket = liveBuckets[seq % LIVE_BUCKET_COUNT];
    bucket.minMv = toBatteryMv(minMv);
    bucket.maxMv = toBatteryMv(maxMv);
    bucket.avgMv = toBatteryMv(static_cast<float>(sumMv) / count);
    bucket.clipped = clipped;
    liveSeq.store(seq + 1, std::memory_order_release);
    crank.step(seq, bucket);
    rippleSum += bucket.maxMv - bucket.minMv;
    ++rippleCount;

    // Keep steps on a fixed 5 ms grid; resync if we fell a whole step behind.
    bucketEndUs += LIVE_BUCKET_US;
    if (static_cast<int32_t>(micros() - bucketEndUs) >= 0) {
      bucketEndUs = micros() + LIVE_BUCKET_US;
    }
    rateSamples += count;
    const uint32_t nowMs = millis();
    if (nowMs - rateStartMs >= 1000) {
      liveSampleRate.store(static_cast<uint32_t>(rateSamples * 1000ULL / (nowMs - rateStartMs)));
      ripplePpMv.store(rippleSum / rippleCount);
      rateStartMs = nowMs;
      rateSamples = 0;
      rippleSum = 0;
      rippleCount = 0;
    }
  }
}

// ---- persistent storage ----
void applyConfig() {
  voltageScale = DIVIDER_RATIO * config.calibrationPpm / 1000000.0f;
  crankThresholdMv.store(config.crankMv);
}

bool inRange(uint32_t value, Range range) {
  return value >= range.min && value <= range.max;
}

bool configValid(const Config &c) {
  return c.magic == CONFIG_MAGIC && inRange(c.sleepSeconds, SLEEP_RANGE) &&
         inRange(c.awakeSeconds, AWAKE_RANGE) && inRange(c.measureSeconds, MEASURE_RANGE) &&
         c.measureSeconds < c.awakeSeconds && inRange(c.lowWarnMv, LOW_WARN_RANGE) &&
         inRange(c.crankMv, CRANK_RANGE) && inRange(c.calibrationPpm, CALIBRATION_RANGE);
}

bool saveConfig() {
  esp_err_t result = nvs_set_blob(store, "cfg", &config, sizeof(config));
  if (result == ESP_OK) {
    result = nvs_commit(store);
  }
  if (result != ESP_OK) {
    Serial.printf("ERROR: Cannot save settings (%d).\n", result);
    return false;
  }
  return true;
}

// ---- network settings (NVS key "net"), edited in Settings ----
struct NetConfig {
  uint32_t magic;
  char apPassword[64];
  char hotspotSsid[33];
  char hotspotPassword[64];
  char mqttHost[65];
  uint16_t mqttPort;
  bool mqttTls;
  char mqttUser[65];
  char mqttPassword[65];
  bool autoUpdate;
};
constexpr uint32_t NET_MAGIC = 0x4EE70001;
NetConfig net = {};

void copyText(char *target, size_t capacity, const char *source) {
  strncpy(target, source, capacity - 1);
  target[capacity - 1] = '\0';
}

bool validApPassword(const char *text) {
  const size_t length = strlen(text);
  return length >= 8 && length <= 63;
}

bool saveNetConfig() {
  esp_err_t result = nvs_set_blob(store, "net", &net, sizeof(net));
  if (result == ESP_OK) {
    result = nvs_commit(store);
  }
  if (result != ESP_OK) {
    Serial.printf("ERROR: Cannot save network settings (%d).\n", result);
    return false;
  }
  return true;
}

void loadNetConfig() {
  NetConfig stored{};
  size_t length = sizeof(stored);
  if (storeReady && nvs_get_blob(store, "net", &stored, &length) == ESP_OK &&
      length == sizeof(stored) && stored.magic == NET_MAGIC) {
    net = stored;
  } else {
    // First boot with this firmware: start from the build's defaults and keep them.
    net = {};
    net.magic = NET_MAGIC;
    copyText(net.apPassword, sizeof(net.apPassword), SEED_AP_PASSWORD);
    copyText(net.hotspotSsid, sizeof(net.hotspotSsid), HOTSPOT_SSID);
    copyText(net.hotspotPassword, sizeof(net.hotspotPassword), HOTSPOT_PASSWORD);
    copyText(net.mqttHost, sizeof(net.mqttHost), MQTT_HOST);
    net.mqttPort = MQTT_PORT;
    net.mqttTls = MQTT_TLS != 0;
    copyText(net.mqttUser, sizeof(net.mqttUser), MQTT_USER);
    copyText(net.mqttPassword, sizeof(net.mqttPassword), MQTT_PASSWORD);
    net.autoUpdate = true;
    if (storeReady && saveNetConfig()) {
      Serial.println("Network settings saved from the build defaults.");
    }
  }
  if (!validApPassword(net.apPassword)) {
    copyText(net.apPassword, sizeof(net.apPassword), DEFAULT_AP_PASSWORD);
  }
}

// ---- car name (NVS key "car"): tells boards in different cars apart ----
constexpr size_t CAR_NAME_MAX = 48;       // bytes: 24 characters, accented ones take two
constexpr size_t CAR_NAME_CHARS = 24;
char carName[CAR_NAME_MAX + 1] = "";  // "" = unnamed
char carSlug[CAR_NAME_MAX + 1] = "car";  // lowercase letters and digits joined by '-'
char apName[33] = "CarBatteryMonitor";
char hostName[32] = "battery-car";  // network name; also http://<hostName>.local

// Allowed: printable characters except quotes and backslashes, which would break JSON.
bool validCarName(const char *text) {
  if (strlen(text) > CAR_NAME_MAX) {
    return false;
  }
  size_t characters = 0;
  for (const char *p = text; *p; ++p) {
    const uint8_t c = static_cast<uint8_t>(*p);
    if (c < 0x20 || c == 0x7f || c == '"' || c == '\\') {
      return false;
    }
    if ((c & 0xC0) != 0x80) {
      ++characters;  // UTF-8 continuation bytes are part of the previous character
    }
  }
  return characters <= CAR_NAME_CHARS;
}

// Plain letter for a common accented Latin letter in UTF-8 (Š -> s, õ -> o), else 0.
// Matches what the dashboard gets from Unicode NFD.
char foldLatin(uint8_t lead, uint8_t next) {
  if (lead == 0xC3) {
    const uint8_t c = next & ~0x20;  // upper and lower case share these
    if (c >= 0x80 && c <= 0x85) return 'a';
    if (c == 0x87) return 'c';
    if (c >= 0x88 && c <= 0x8B) return 'e';
    if (c >= 0x8C && c <= 0x8F) return 'i';
    if (c == 0x91) return 'n';
    if (c >= 0x92 && c <= 0x96) return 'o';
    if (c >= 0x99 && c <= 0x9C) return 'u';
    if (c == 0x9D || next == 0xBF) return 'y';
  }
  if (lead == 0xC4 && (next == 0x8C || next == 0x8D)) return 'c';
  if (lead == 0xC5 && (next == 0xA0 || next == 0xA1)) return 's';
  if (lead == 0xC5 && (next == 0xBD || next == 0xBE)) return 'z';
  return 0;
}

void applyCarName() {
  size_t n = 0;
  for (const char *p = carName; *p && n < 20; ++p) {
    char c = *p;
    const char folded = p[1] ? foldLatin(static_cast<uint8_t>(p[0]), static_cast<uint8_t>(p[1])) : 0;
    if (folded) {
      c = folded;
      ++p;
    }
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
      carSlug[n++] = c;
    } else if (c >= 'A' && c <= 'Z') {
      carSlug[n++] = static_cast<char>(c - 'A' + 'a');
    } else if (n > 0 && carSlug[n - 1] != '-') {
      carSlug[n++] = '-';
    }
  }
  while (n > 0 && carSlug[n - 1] == '-') {
    --n;
  }
  carSlug[n] = '\0';
  if (n == 0) {
    copyText(carSlug, sizeof(carSlug), "car");
    copyText(apName, sizeof(apName), AP_PREFIX);
  } else {
    // Wi-Fi names have at most 32 characters: keep 14 of the slug, without a trailing dash.
    char shortSlug[15];
    copyText(shortSlug, sizeof(shortSlug), carSlug);
    for (size_t i = strlen(shortSlug); i > 0 && shortSlug[i - 1] == '-'; --i) {
      shortSlug[i - 1] = '\0';
    }
    snprintf(apName, sizeof(apName), "%s-%s", AP_PREFIX, shortSlug);
  }
  snprintf(hostName, sizeof(hostName), "battery-%s", carSlug);
}

void loadCarName() {
  size_t length = sizeof(carName);
  if (!storeReady || nvs_get_str(store, "car", carName, &length) != ESP_OK || !validCarName(carName)) {
    copyText(carName, sizeof(carName), validCarName(CAR_NAME) ? CAR_NAME : "");
  }
  applyCarName();
}

bool saveCarName(const char *name) {
  esp_err_t result = nvs_set_str(store, "car", name);
  if (result == ESP_OK) {
    result = nvs_commit(store);
  }
  if (result != ESP_OK) {
    return false;
  }
  copyText(carName, sizeof(carName), name);
  applyCarName();
  return true;
}

bool hotspotEnabled() { return net.hotspotSsid[0] != '\0'; }
bool mqttEnabled() { return hotspotEnabled() && net.mqttHost[0] != '\0'; }

void loadDeepSleep() {
  uint8_t value = 1;
  if (storeReady && nvs_get_u8(store, "sleep", &value) == ESP_OK) {
    deepSleepEnabled = value != 0;
  }
}

bool saveDeepSleep(bool enabled) {
  esp_err_t result = nvs_set_u8(store, "sleep", enabled ? 1 : 0);
  if (result == ESP_OK) {
    result = nvs_commit(store);
  }
  if (result != ESP_OK) {
    return false;
  }
  deepSleepEnabled = enabled;
  return true;
}

bool capacityValid(uint32_t ah) { return ah == 0 || (ah >= CAPACITY_MIN_AH && ah <= CAPACITY_MAX_AH); }

void loadBattery() {
  uint8_t type = 0;
  uint16_t ah = 0;
  if (storeReady && nvs_get_u8(store, "btype", &type) == ESP_OK && type < BATTERY_PROFILE_COUNT) {
    batteryType = type;
  }
  if (storeReady && nvs_get_u16(store, "bah", &ah) == ESP_OK && capacityValid(ah)) {
    batteryAh = ah;
  }
  uint32_t fitted = 0;
  if (storeReady && nvs_get_u32(store, "bfit", &fitted) == ESP_OK && validDate(fitted)) {
    batteryFitted = fitted;
  }
  uint16_t weak = batteryProfile().weakMv;
  if (storeReady && nvs_get_u16(store, "weakmv", &weak) == ESP_OK && weak >= 6000 && weak <= 11500) {
    weakCrankMv = weak;
  } else {
    weakCrankMv = batteryProfile().weakMv;
  }
  int16_t offset = 0;
  if (storeReady && nvs_get_i16(store, "toff", &offset) == ESP_OK && abs(offset) <= TEMP_OFFSET_MAX_DECI) {
    tempOffsetDeci = offset;
  }
}

bool saveTempOffset(int16_t deci) {
  esp_err_t result = nvs_set_i16(store, "toff", deci);
  if (result == ESP_OK) {
    result = nvs_commit(store);
  }
  if (result != ESP_OK) {
    return false;
  }
  tempOffsetDeci = deci;
  return true;
}

bool saveFitted(uint32_t date) {
  esp_err_t result = nvs_set_u32(store, "bfit", date);
  if (result == ESP_OK) {
    result = nvs_commit(store);
  }
  if (result != ESP_OK) {
    return false;
  }
  batteryFitted = date;
  return true;
}

bool saveWeakCrank(uint16_t mv) {
  esp_err_t result = nvs_set_u16(store, "weakmv", mv);
  if (result == ESP_OK) {
    result = nvs_commit(store);
  }
  if (result != ESP_OK) {
    return false;
  }
  weakCrankMv = mv;
  return true;
}

bool saveBattery(uint8_t type, uint16_t ah) {
  esp_err_t result = nvs_set_u8(store, "btype", type);
  if (result == ESP_OK) {
    result = nvs_set_u16(store, "bah", ah);
  }
  if (result == ESP_OK) {
    result = nvs_commit(store);
  }
  if (result != ESP_OK) {
    return false;
  }
  batteryType = type;
  batteryAh = ah;
  return true;
}

void loadConfig() {
  Config stored{};
  size_t length = sizeof(stored);
  if (storeReady && nvs_get_blob(store, "cfg", &stored, &length) == ESP_OK &&
      length == sizeof(stored) && configValid(stored)) {
    config = stored;
  } else {
    config = DEFAULT_CONFIG;
  }
  applyConfig();
}

void resetHealth() {
  health = {};
  health.magic = HEALTH_MAGIC;
  health.lastRestVoltage = NAN;
  health.previousDrain = NAN;
  health.chargeVoltage = NAN;
  health.rippleMv = NAN;
  health.noiseMv = NAN;
  health.dayMin = health.dayMax = health.dayRestMin = NAN;
}

void saveHealth() {
  if (!storeReady) {
    return;
  }
  esp_err_t result = nvs_set_blob(store, "health", &health, sizeof(health));
  if (result == ESP_OK) {
    result = nvs_commit(store);
  }
  if (result != ESP_OK) {
    Serial.printf("ERROR: Cannot save battery health (%d).\n", result);
  }
}

void loadHealth() {
  if (health.magic == HEALTH_MAGIC) {
    return;  // kept in RTC memory through deep sleep
  }
  HealthState stored{};
  size_t length = sizeof(stored);
  if (storeReady && nvs_get_blob(store, "health", &stored, &length) == ESP_OK &&
      length == sizeof(stored) && stored.magic == HEALTH_MAGIC) {
    health = stored;
    Serial.println("Battery health restored from flash.");
  } else {
    resetHealth();
  }
}

bool saveClock() {
  if (!storeReady || !clockReady()) {
    Serial.println("ERROR: Clock or persistent clock storage is not ready.");
    return false;
  }
  esp_err_t result = nvs_set_u64(store, "utc", static_cast<uint64_t>(time(nullptr)));
  if (result == ESP_OK) {
    result = nvs_commit(store);
  }
  if (result != ESP_OK) {
    Serial.printf("ERROR: Cannot save clock checkpoint (%d).\n", result);
    return false;
  }
  lastClockSaveMs = millis();
  return true;
}

enum class ClockSetResult { Ok, Invalid, Error };

ClockSetResult setClockFromText(const char *value, const char *&error) {
  for (const char *p = value; *p; ++p) {
    if (*p < '0' || *p > '9') {
      error = "SETTIME expects Unix seconds as decimal digits.";
      return ClockSetResult::Invalid;
    }
  }
  errno = 0;
  char *end = nullptr;
  const unsigned long long seconds = strtoull(value, &end, 10);
  if (value == end || *end != '\0' || errno == ERANGE ||
      seconds < static_cast<unsigned long long>(MIN_TIMESTAMP) ||
      seconds > static_cast<unsigned long long>(std::numeric_limits<time_t>::max())) {
    error = "Timestamp outside supported range (2024 onward).";
    return ClockSetResult::Invalid;
  }
  struct timeval tv {};
  tv.tv_sec = static_cast<time_t>(seconds);
  if (settimeofday(&tv, nullptr) != 0) {
    error = "Failed to set clock.";
    return ClockSetResult::Error;
  }
  clockWasSet = true;
  if (!saveClock()) {
    loggingFailed = true;
    error = "Clock set in RAM but NOT saved. Logging stopped; resolve the storage error.";
    return ClockSetResult::Error;
  }
  return ClockSetResult::Ok;
}

void openStore() {
  const esp_err_t result = nvs_open("battery-clock", NVS_READWRITE, &store);
  if (result != ESP_OK) {
    loggingFailed = true;
    Serial.printf("ERROR: Cannot open persistent storage (%d).\n", result);
    return;
  }
  storeReady = true;
}

void restoreClock() {
  if (!storeReady) {
    clockWasSet = false;
    return;
  }
  lastClockSaveMs = millis();
  if (clockReady()) {
    Serial.println("RTC clock retained.");
    return;
  }
  clockWasSet = false;
  uint64_t storedSeconds = 0;
  const esp_err_t result = nvs_get_u64(store, "utc", &storedSeconds);
  if (result == ESP_ERR_NVS_NOT_FOUND) {
    Serial.println("No saved clock. Send SETTIME once to begin logging.");
    return;
  }
  if (result != ESP_OK) {
    loggingFailed = true;
    Serial.printf("ERROR: Cannot read saved clock (%d).\n", result);
    return;
  }
  if (storedSeconds < static_cast<uint64_t>(MIN_TIMESTAMP) ||
      storedSeconds > static_cast<uint64_t>(std::numeric_limits<time_t>::max())) {
    Serial.println("ERROR: Saved clock is invalid. Send SETTIME to replace it.");
    return;
  }
  struct timeval tv {};
  tv.tv_sec = static_cast<time_t>(storedSeconds);
  if (settimeofday(&tv, nullptr) != 0) {
    loggingFailed = true;
    Serial.println("ERROR: Cannot restore saved clock.");
    return;
  }
  clockWasSet = true;
  Serial.println("Clock restored from flash; elapsed time since checkpoint is unknown.");
}

void serviceClockCheckpoint() {
  if (!loggingFailed && clockReady() &&
      millis() - lastClockSaveMs >= CLOCK_CHECKPOINT_INTERVAL_MS && !saveClock()) {
    loggingFailed = true;
    Serial.println("Logging stopped; clock checkpoint failed.");
  }
}

void setStatusLed(bool on) {
  digitalWrite(STATUS_LED_PIN, on ? LOW : HIGH);
}

void serviceStatusLed() {
  if (simulatedSleepActive) {
    setStatusLed(false);
  } else if (voltageChecked && !voltagePresent) {
    setStatusLed((millis() / 250) % 2 == 0);
  } else {
    setStatusLed(true);
  }
}

bool readBatteryVoltage(float &voltage) {
  analogRead(BATTERY_PIN);
  delay(20);
  uint32_t millivolts = 0;
  for (unsigned i = 0; i < 64; ++i) {
    setStatusLed((i / 16) % 2 != 0);
    const uint32_t raw = analogRead(BATTERY_PIN);
    const uint32_t mv = analogReadMilliVolts(BATTERY_PIN);
    if (raw >= 4000 || mv >= ADC_CLIP_MV) {
      setStatusLed(true);
      Serial.println("ERROR: ADC near/above its range. Use a higher divider ratio.");
      return false;
    }
    millivolts += mv;
    delay(10);
  }
  setStatusLed(true);
  voltage = (millivolts / 64.0f / 1000.0f) * voltageScale;
  return true;
}

void printHelp() {
  Serial.println("SETTIME <Unix seconds UTC> - set and persist clock; requires voltage >1V to log");
  Serial.printf("Cycle: awake %us, measure every %us, then %s %us.\n", config.awakeSeconds,
                config.measureSeconds, deepSleepEnabled ? "deep sleep" : "idle (deep sleep off)",
                config.sleepSeconds);
  Serial.println("At <=1V: stay awake, flash LED, recheck regularly; no CSV rows.");
  Serial.println("DUMP - print CSV between BEGIN CSV and END CSV");
  Serial.println("FORMAT ERASE - erase ALL stored logs and initialize flash");
  Serial.println("HELP - show commands");
  Serial.printf("Car: %s. Password-protected Wi-Fi: %s; dashboard: http://192.168.4.1\n",
                carName[0] ? carName : "(no name)", apName);
  Serial.printf("On the hotspot or home network: http://%s.local\n", hostName);
  Serial.printf("Battery: %s, %s.\n", batteryProfile().label,
                batteryAh ? (String(batteryAh) + " Ah").c_str() : "capacity not set");
  Serial.println("Reset to access commands. Saved clock resumes automatically after power loss.");
}

// ---- CSV files ----
bool prepareCsv() {
  if (unlink(UTC_BACKUP_VFS_PATH) == 0) {
    Serial.println("Removed obsolete voltages-utc.csv.");
  } else if (errno != ENOENT) {
    Serial.println("ERROR: Cannot remove obsolete voltages-utc.csv.");
  }
  struct stat current {};
  if (stat(CSV_VFS_PATH, &current) != 0) {
    if (errno == ENOENT) {
      return true;
    }
    Serial.println("ERROR: Cannot inspect CSV.");
    return false;
  }
  if (current.st_size == 0) {
    return true;
  }
  FILE *file = fopen(CSV_VFS_PATH, "r");
  if (file == nullptr) {
    Serial.println("ERROR: Cannot read CSV header.");
    return false;
  }
  char header[64] = {};
  bool ok = fgets(header, sizeof(header), file) != nullptr && ferror(file) == 0;
  if (fclose(file) != 0) {
    ok = false;
  }
  if (!ok) {
    Serial.println("ERROR: Cannot read CSV header.");
    return false;
  }
  if (strcmp(header, CSV_HEADER) == 0) {
    return true;
  }
  Serial.println("ERROR: Unrecognized CSV header; existing file left untouched. Clear the log to continue.");
  return false;
}

bool formatLocal(time_t when, const char *format, char *out, size_t capacity) {
  struct tm local {};
  return localtime_r(&when, &local) != nullptr && strftime(out, capacity, format, &local) > 0;
}

bool formatCsvTimestamp(time_t now, char *timestamp, size_t capacity) {
  char date[24];
  char offset[8];
  if (!formatLocal(now, "%Y-%m-%dT%H:%M:%S", date, sizeof(date)) ||
      !formatLocal(now, "%z", offset, sizeof(offset)) || strlen(offset) != 5) {
    return false;
  }
  const int length = snprintf(timestamp, capacity, "%s%.3s:%s", date, offset, offset + 3);
  return length > 0 && static_cast<size_t>(length) < capacity;
}

int32_t localDayKey(time_t when) {
  struct tm local {};
  if (localtime_r(&when, &local) == nullptr) {
    return 0;
  }
  return (local.tm_year + 1900) * 10000 + (local.tm_mon + 1) * 100 + local.tm_mday;
}

bool flashSpace(size_t &total, size_t &used) {
  const esp_err_t result = esp_littlefs_info("spiffs", &total, &used);
  if (result != ESP_OK || used > total) {
    Serial.printf("ERROR: Cannot determine flash space (%d).\n", result);
    return false;
  }
  return true;
}

// Appends one row (with a header for a new file); rejects a torn final row
// rather than silently joining two rows.
bool appendCsvRow(const char *vfsPath, const char *header, const char *row) {
  struct stat info {};
  const int statResult = stat(vfsPath, &info);
  if (statResult != 0 && errno != ENOENT) {
    Serial.printf("ERROR: Cannot inspect %s.\n", vfsPath);
    return false;
  }
  if (statResult == 0 && info.st_size > 0) {
    FILE *existing = fopen(vfsPath, "r");
    const bool intact = existing != nullptr && fseek(existing, info.st_size - 1, SEEK_SET) == 0 &&
                        fgetc(existing) == '\n';
    if (existing != nullptr) {
      fclose(existing);
    }
    if (!intact) {
      Serial.printf("ERROR: %s has an incomplete final row. Download and recover it first.\n", vfsPath);
      return false;
    }
  }
  size_t total = 0;
  size_t used = 0;
  if (!flashSpace(total, used)) {
    return false;
  }
  if (total - used < 4096 && unlink(OLD_CSV_VFS_PATH) == 0) {
    Serial.println("Flash nearly full; deleted the oldest log file.");
    if (!flashSpace(total, used)) {
      return false;
    }
  }
  if (total - used < 4096) {
    Serial.println("ERROR: Flash is full. Download, then clear the log.");
    return false;
  }
  FILE *file = fopen(vfsPath, "a");
  if (file == nullptr) {
    Serial.printf("ERROR: Cannot open %s for append.\n", vfsPath);
    return false;
  }
  bool ok = true;
  if (statResult != 0 || info.st_size == 0) {
    ok = fputs(header, file) >= 0;
  }
  if (ok) {
    ok = fputs(row, file) >= 0;
  }
  // Arduino File::flush discards flush/fsync errors; check them explicitly.
  if (fflush(file) != 0 || fsync(fileno(file)) != 0) {
    ok = false;
  }
  if (fclose(file) != 0) {
    ok = false;
  }
  if (!ok) {
    Serial.printf("ERROR: Write to %s failed.\n", vfsPath);
  }
  return ok;
}

// Keeps the log endless: when voltages.csv reaches its share of the flash it
// becomes voltages.1.csv (replacing the previous one) and a new file starts.
void rotateLogIfNeeded() {
  struct stat info {};
  size_t total = 0;
  size_t used = 0;
  if (stat(CSV_VFS_PATH, &info) != 0 || !flashSpace(total, used) ||
      info.st_size < static_cast<off_t>(total * LOG_ROTATE_FRACTION)) {
    return;
  }
  unlink(OLD_CSV_VFS_PATH);
  if (rename(CSV_VFS_PATH, OLD_CSV_VFS_PATH) == 0) {
    Serial.println("Log rotated: voltages.csv is now voltages.1.csv.");
  } else {
    Serial.println("ERROR: Log rotation failed.");
  }
}

bool appendMeasurement(float voltage) {
  rotateLogIfNeeded();
  char timestamp[32];
  if (!clockReady() || !formatCsvTimestamp(time(nullptr), timestamp, sizeof(timestamp))) {
    Serial.println("ERROR: Cannot format Tallinn clock; SETTIME may be required.");
    return false;
  }
  char row[64];
  const int length = snprintf(row, sizeof(row), "%s,%.3f\n", timestamp, voltage);
  if (length <= 0 || static_cast<size_t>(length) >= sizeof(row)) {
    Serial.println("ERROR: Cannot construct CSV row.");
    return false;
  }
  if (!appendCsvRow(CSV_VFS_PATH, CSV_HEADER, row)) {
    return false;
  }
  Serial.print("Saved: ");
  Serial.print(row);
  return true;
}

// ---- battery health ----
String jsonNumber(float value, unsigned decimals) {
  return std::isnan(value) ? String("null") : String(value, decimals);
}

// Engine running or charger on. Once charging, it takes a clearly lower voltage to end it, so a
// smart alternator hovering at the limit doesn't look like repeated starts. Not for lithium,
// which can rest that close to its limit.
bool isCharging(float voltage) {
  const BatteryProfile &profile = batteryProfile();
  return voltage >= profile.chargingV - (health.charging && !profile.flat ? CHARGING_HYSTERESIS_V : 0.0f);
}

bool isRested(time_t now) {
  return !health.charging &&
         (health.lastChargeEpoch == 0 || now - health.lastChargeEpoch >= REST_SECONDS);
}

// ---- temperature: optional BME680 (e.g. Pimoroni breakout) on I2C, SDA GPIO 6, SCL GPIO 7 ----
// The sensor sits in the air near the battery. A battery follows the air around it over hours, so
// its temperature is estimated by smoothing the air reading with a 2 h time constant. It is used to
// read lead-acid resting voltages as at 25 °C (open-circuit voltage rises about 0.23 mV/°C per
// cell), to move the charging limits (chargers lower the voltage about 3 mV/°C per cell as the
// battery warms), to adjust crank dips, which deepen in the cold, and to warn against charging
// lithium below 0 °C. Without a sensor everything works as before, uncorrected.
constexpr int I2C_SDA_PIN = 6;
constexpr int I2C_SCL_PIN = 7;
constexpr float BATTERY_TEMP_TAU_S = 7200;
constexpr float OCV_V_PER_C = 0.0014f;    // 12 V lead-acid: 6 cells x 0.23 mV
constexpr float CHARGE_V_PER_C = 0.018f;  // 12 V lead-acid: 6 cells x 3 mV
uint8_t bmeAddress = 0;                   // 0x76 or 0x77; 0 = not found
uint16_t bmeT1 = 0;
int16_t bmeT2 = 0;
int8_t bmeT3 = 0;
float airTempC = NAN;
RTC_DATA_ATTR float batteryTempC = NAN;   // estimate, kept through deep sleep
RTC_DATA_ATTR int64_t batteryTempEpoch = 0;
RTC_DATA_ATTR uint8_t tempFailures = 0;

bool bmeWrite(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(bmeAddress);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

bool bmeRead(uint8_t reg, uint8_t *data, uint8_t n) {
  Wire.beginTransmission(bmeAddress);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(bmeAddress, n) != n) {
    return false;
  }
  for (uint8_t i = 0; i < n; ++i) {
    data[i] = Wire.read();
  }
  return true;
}

// Looks for the sensor and reads its temperature calibration.
bool bmeFind() {
  static bool wireStarted = false;
  if (!wireStarted) {
    wireStarted = Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN, 100000);
  }
  for (uint8_t address : {0x76, 0x77}) {
    bmeAddress = address;
    uint8_t id = 0, t1[2], t23[3];
    if (bmeRead(0xD0, &id, 1) && id == 0x61 && bmeWrite(0xE0, 0xB6)) {  // chip id, soft reset
      delay(10);
      if (bmeRead(0xE9, t1, 2) && bmeRead(0x8A, t23, 3)) {
        bmeT1 = static_cast<uint16_t>(t1[0] | t1[1] << 8);
        bmeT2 = static_cast<int16_t>(t23[0] | t23[1] << 8);
        bmeT3 = static_cast<int8_t>(t23[2]);
        return bmeWrite(0x71, 0x00) && bmeWrite(0x72, 0x00);  // gas heater and humidity off
      }
    }
  }
  bmeAddress = 0;
  return false;
}

// One forced-mode temperature reading (Bosch's float compensation).
bool bmeMeasure(float &celsius) {
  uint8_t status = 0, raw[3];
  if (!bmeWrite(0x74, 0x41)) {  // temperature x2, pressure off, forced mode
    return false;
  }
  for (uint8_t i = 0; i < 20 && !(status & 0x80); ++i) {
    delay(5);
    if (!bmeRead(0x1D, &status, 1)) {
      return false;
    }
  }
  if (!(status & 0x80) || !bmeRead(0x22, raw, 3)) {
    return false;
  }
  const float adc = static_cast<float>(static_cast<uint32_t>(raw[0]) << 12 | raw[1] << 4 | raw[2] >> 4);
  const float d = adc / 131072.0f - bmeT1 / 8192.0f;
  celsius = ((adc / 16384.0f - bmeT1 / 1024.0f) * bmeT2 + d * d * bmeT3 * 16.0f) / 5120.0f;
  return celsius > -40 && celsius < 85;
}

// Called with every reading. Looks for a missing sensor at most every 10 minutes.
void readTemperature() {
  static bool probed = false;
  static uint32_t probeMs = 0;
  if (bmeAddress == 0 && (!probed || millis() - probeMs >= 600000)) {
    probed = true;
    probeMs = millis();
    if (bmeFind()) {
      Serial.printf("BME680 temperature sensor found at 0x%02X.\n", bmeAddress);
    }
  }
  float celsius = NAN;
  if (bmeAddress == 0 || !bmeMeasure(celsius)) {
    if (bmeAddress) {
      Serial.println("ERROR: Cannot read the BME680; looking for it again.");
      bmeAddress = 0;
    }
    airTempC = NAN;
    if (tempFailures < 5 && ++tempFailures >= 5) {
      batteryTempC = NAN;  // sensor gone: stop correcting
    }
    return;
  }
  tempFailures = 0;
  celsius += tempOffsetDeci / 10.0f;  // calibration
  airTempC = celsius;
  const int64_t now = time(nullptr);
  const int64_t dt = now - batteryTempEpoch;
  if (std::isnan(batteryTempC) || dt < 0 || dt > 6 * 3600) {
    batteryTempC = celsius;  // first reading, or the clock jumped
  } else {
    batteryTempC += (celsius - batteryTempC) * (1 - expf(-dt / BATTERY_TEMP_TAU_S));
  }
  batteryTempEpoch = now;
}

float clampf(float x, float lo, float hi) { return std::min(hi, std::max(lo, x)); }

// A lead-acid resting voltage as it would read at 25 °C; unchanged without a temperature or for lithium.
float restAt25(float voltage) {
  if (std::isnan(batteryTempC) || batteryProfile().flat) {
    return voltage;
  }
  return voltage + OCV_V_PER_C * (25 - clampf(batteryTempC, -30, 50));
}

// Charging limits for the battery temperature (lead-acid, moved from 0 to 40 °C). Only the moves that
// avoid false alarms are made: the upper limit rises in the cold, and both fall in the heat.
void chargeLimits(float &low, float &high) {
  const BatteryProfile &profile = batteryProfile();
  low = profile.chargeLow;
  high = profile.chargeHigh;
  if (std::isnan(batteryTempC) || profile.flat) {
    return;
  }
  const float shift = CHARGE_V_PER_C * (25 - clampf(batteryTempC, 0, 40));  // positive when cold
  high += shift;
  low += std::min(0.0f, shift);
}

// Resting voltage to charge for the chosen battery type, at 25 °C (corrected with a temperature).
float stateOfCharge(float voltage) {
  const float *table = batteryProfile().restV;
  voltage = restAt25(voltage);
  if (voltage <= table[0]) {
    return 0;
  }
  for (size_t i = 1; i < 11; ++i) {
    if (voltage <= table[i]) {
      return (i - 1 + (voltage - table[i - 1]) / (table[i] - table[i - 1])) * 10.0f;
    }
  }
  return 100;
}

// Rough parked current from the drain rate (V/day) and the capacity: the voltage-to-charge
// slope of the battery type turns volts into Ah. NAN without a capacity or a drain rate.
float drainMilliamps(float voltsPerDay) {
  const float *table = batteryProfile().restV;
  if (batteryAh == 0 || std::isnan(voltsPerDay) || batteryProfile().flat) {
    return NAN;
  }
  const float fractionPerDay = std::max(0.0f, voltsPerDay) / (table[10] - table[0]);
  return fractionPerDay * batteryAh * 1000.0f / 24.0f;
}

// V/day lost while parked (positive = falling); NAN until enough data.
float drainRate() {
  const double n = health.drainPoints;
  if (health.drainPoints < DRAIN_MIN_POINTS || health.drainLastT < DRAIN_MIN_HOURS) {
    return NAN;
  }
  const double denominator = n * health.sumTT - health.sumT * health.sumT;
  if (denominator <= 0) {
    return NAN;
  }
  const double slope = (n * health.sumTV - health.sumT * health.sumV) / denominator;  // V/h
  return static_cast<float>(-slope * 24.0);
}

void resetDrain() {
  health.drainStartEpoch = 0;
  health.drainPoints = 0;
  health.sumT = health.sumV = health.sumTT = health.sumTV = 0;
  health.drainLastT = 0;
}

bool appendDailyRow() {
  if (health.dayCount == 0 || health.dayKey == 0) {
    return true;
  }
  char row[96];
  char restMin[12] = "";
  if (!std::isnan(health.dayRestMin)) {
    snprintf(restMin, sizeof(restMin), "%.3f", health.dayRestMin);
  }
  snprintf(row, sizeof(row), "%04ld-%02ld-%02ld,%.3f,%.3f,%.3f,%s,%lu,%u\n",
           static_cast<long>(health.dayKey / 10000), static_cast<long>(health.dayKey / 100 % 100),
           static_cast<long>(health.dayKey % 100), health.dayMin, health.dayMax,
           health.daySum / health.dayCount, restMin, static_cast<unsigned long>(health.dayCount),
           health.dayStarts);
  return appendCsvRow(DAILY_VFS_PATH, DAILY_HEADER, row);
}

void resetDay(int32_t dayKey) {
  health.dayKey = dayKey;
  health.dayMin = health.dayMax = health.dayRestMin = NAN;
  health.daySum = 0;
  health.dayCount = 0;
  health.dayStarts = 0;
}

// Closes the previous day into daily.csv when the local date changes.
void rollDay(time_t now) {
  const int32_t key = localDayKey(now);
  if (key == 0 || key == health.dayKey) {
    return;
  }
  if (filesystemReady && !appendDailyRow()) {
    Serial.println("ERROR: Cannot write the daily summary.");
  }
  resetDay(key);
}

void recordLastStart(time_t when, float before, float min, float after);

// ---- cranking health (NVS key "crank") ----
// Each captured start gets a score from 0 to 100 against this battery's reference: the medians of
// its first CRANK_REF_STARTS captured starts, kept until a new battery is fitted. A dip deeper or
// longer than the reference, a slow recovery and a dip below the weak-crank level cost points.
// The board's verdict is the median of the last few scores, so one cold morning doesn't decide it,
// and monthly averages show the trend. crankScore() in web_ui.h uses the same formula.
constexpr uint8_t CRANK_REF_STARTS = 20;
constexpr uint8_t CRANK_MIN_REF = 5;      // starts needed before scoring
constexpr uint8_t CRANK_RECENT = 5;       // scores in the verdict
constexpr uint8_t CRANK_MONTHS = 12;
constexpr uint32_t CRANK_MAGIC = 0xC4A4C002;
constexpr int8_t NO_TEMP = -128;
struct CrankMonth {
  uint16_t ym;         // year * 12 + month (0-11); 0 = unused
  uint16_t starts;
  uint16_t scored;
  float sumDrop;       // before - lowest, V
  float sumScore;
  float minV;
  uint16_t temps;      // starts with a battery temperature
  float sumTemp;
};
struct CrankStats {
  uint32_t magic;
  uint8_t refCount;
  uint8_t recentCount;
  uint8_t recentNext;
  int8_t recent[CRANK_RECENT];
  float refDrop[CRANK_REF_STARTS];
  uint16_t refBelowMs[CRANK_REF_STARTS];
  int8_t refTemp[CRANK_REF_STARTS];  // °C, NO_TEMP if unknown
  CrankMonth months[CRANK_MONTHS];  // oldest first
  // least-squares sums of dip depth (V) against battery temperature (°C), over all starts with one
  uint16_t tempN;
  int8_t tempMin, tempMax;
  double sumT, sumD, sumTT, sumTD;
};
CrankStats crank{};

template <typename T>
float medianOf(const T *values, uint8_t n) {
  float sorted[CRANK_REF_STARTS];
  for (uint8_t i = 0; i < n; ++i) {
    sorted[i] = values[i];
    for (uint8_t j = i; j > 0 && sorted[j] < sorted[j - 1]; --j) {
      std::swap(sorted[j], sorted[j - 1]);
    }
  }
  return n == 0 ? NAN : n % 2 ? sorted[n / 2] : (sorted[n / 2 - 1] + sorted[n / 2]) / 2;
}

float crankRefDrop() { return medianOf(crank.refDrop, crank.refCount); }
float crankRefBelowMs() { return medianOf(crank.refBelowMs, crank.refCount); }

// This battery's own change of dip depth with temperature, V per °C (negative: deeper in the cold),
// learned once 10 starts with a temperature span at least 10 °C; NAN until then.
float crankTempSlope() {
  const double n = crank.tempN;
  const double d = n * crank.sumTT - crank.sumT * crank.sumT;
  if (crank.tempN < 10 || crank.tempMax - crank.tempMin < 10 || d <= 0) {
    return NAN;
  }
  return clampf(static_cast<float>((n * crank.sumTD - crank.sumT * crank.sumD) / d), -0.05f, 0);
}

// A dip depth as it would be at 25 °C; unchanged without a slope or a temperature.
float dropAt25(float drop, float tempC, float slope) {
  return std::isnan(slope) || std::isnan(tempC) ? drop : drop - slope * (tempC - 25);
}

// Reference dip adjusted to 25 °C.
float crankRefDrop25() {
  const float slope = crankTempSlope();
  float drops[CRANK_REF_STARTS];
  for (uint8_t i = 0; i < crank.refCount; ++i) {
    drops[i] = dropAt25(crank.refDrop[i], crank.refTemp[i] == NO_TEMP ? NAN : crank.refTemp[i], slope);
  }
  return medianOf(drops, crank.refCount);
}

// 0-100, or -1 while the reference is still being learned. Dips are compared at 25 °C once the
// temperature slope is known and the start has a temperature.
int crankScore(float before, float min, uint32_t belowMs, float after, float tempC) {
  if (crank.refCount < CRANK_MIN_REF || std::isnan(before) || std::isnan(min)) {
    return -1;
  }
  const float slope = crankTempSlope();
  const bool adjust = !std::isnan(slope) && !std::isnan(tempC);
  const float refDrop = std::max(0.3f, adjust ? crankRefDrop25() : crankRefDrop());
  const float drop = adjust ? dropAt25(before - min, tempC, slope) : before - min;
  const float refBelow = std::max(200.0f, crankRefBelowMs());
  float score = 100;
  score -= std::min(40.0f, std::max(0.0f, (drop - refDrop) / refDrop * 100));  // 10% deeper: -10
  score -= std::min(20.0f, std::max(0.0f, (belowMs - refBelow) / refBelow * 10));     // twice as long: -10
  if (!std::isnan(after) && after < batteryProfile().chargingV) {                     // not charging yet
    score -= std::min(20.0f, std::max(0.0f, (before - after - 0.1f) * 50));            // 0.3 V short: -10
  }
  if (min * 1000 < weakCrankMv) {
    score = std::min(score, 35.0f);
  }
  return static_cast<int>(lroundf(std::max(0.0f, score)));
}

// Median of the last few scores, or -1.
int crankHealth() {
  return crank.recentCount ? static_cast<int>(lroundf(medianOf(crank.recent, crank.recentCount))) : -1;
}

const char *crankGrade(int score) {
  return score < 0 ? nullptr : score >= 70 ? "good" : score >= 40 ? "weak" : "replace";
}

// Adds a captured start; ym = year * 12 + month (0-11).
int crankAdd(uint16_t ym, float before, float min, uint32_t belowMs, float after, float tempC) {
  if (std::isnan(before) || std::isnan(min) || before <= min) {
    return -1;
  }
  const int score = crankScore(before, min, belowMs, after, tempC);
  const bool hasTemp = !std::isnan(tempC);
  const int8_t temp = hasTemp ? static_cast<int8_t>(lroundf(clampf(tempC, -40, 85))) : NO_TEMP;
  if (crank.refCount < CRANK_REF_STARTS) {
    crank.refDrop[crank.refCount] = before - min;
    crank.refBelowMs[crank.refCount] = static_cast<uint16_t>(std::min<uint32_t>(belowMs, 65535));
    crank.refTemp[crank.refCount] = temp;
    ++crank.refCount;
  }
  if (hasTemp && crank.tempN < 65535) {
    const double d = before - min;
    ++crank.tempN;
    crank.sumT += tempC;
    crank.sumD += d;
    crank.sumTT += static_cast<double>(tempC) * tempC;
    crank.sumTD += tempC * d;
    crank.tempMin = std::min(crank.tempMin, temp);
    crank.tempMax = std::max(crank.tempMax, temp);
  }
  if (score >= 0) {
    crank.recent[crank.recentNext] = static_cast<int8_t>(score);
    crank.recentNext = (crank.recentNext + 1) % CRANK_RECENT;
    crank.recentCount = std::min<uint8_t>(crank.recentCount + 1, CRANK_RECENT);
  }
  CrankMonth *month = &crank.months[CRANK_MONTHS - 1];
  if (month->ym != ym) {
    if (month->ym > ym) {
      return score;  // older than the newest month: only the reference and verdict use it
    }
    memmove(&crank.months[0], &crank.months[1], sizeof(CrankMonth) * (CRANK_MONTHS - 1));
    *month = CrankMonth{ym, 0, 0, 0, 0, min, 0, 0};
  }
  ++month->starts;
  if (hasTemp) {
    ++month->temps;
    month->sumTemp += tempC;
  }
  month->sumDrop += before - min;
  month->minV = std::min(month->minV, min);
  if (score >= 0) {
    ++month->scored;
    month->sumScore += score;
  }
  return score;
}

bool saveCrank() {
  esp_err_t result = nvs_set_blob(store, "crank", &crank, sizeof(crank));
  if (result == ESP_OK) {
    result = nvs_commit(store);
  }
  return result == ESP_OK;
}

void resetCrank() {
  crank = CrankStats{};
  crank.magic = CRANK_MAGIC;
  crank.tempMin = 127;
  crank.tempMax = -127;
}

// starts.csv from before 1.10 has no temperature column: add an empty one.
void migrateStarts() {
  FILE *in = fopen(STARTS_VFS_PATH, "r");
  char line[128];
  if (in == nullptr) {
    return;
  }
  if (fgets(line, sizeof(line), in) == nullptr || strcmp(line, STARTS_HEADER_V1) != 0) {
    fclose(in);
    return;
  }
  constexpr char TEMP_PATH[] = "/littlefs/starts.tmp";
  FILE *out = fopen(TEMP_PATH, "w");
  bool ok = out != nullptr && fputs(STARTS_HEADER, out) >= 0;
  while (ok && fgets(line, sizeof(line), in) != nullptr) {
    const size_t length = strlen(line);
    if (length > 1 && line[length - 1] == '\n') {  // a torn last row is dropped
      line[length - 1] = '\0';
      ok = fprintf(out, "%s,\n", line) > 0;
    }
  }
  ok = ok && ferror(in) == 0;
  fclose(in);
  if (out != nullptr && fclose(out) != 0) {
    ok = false;
  }
  if (ok && rename(TEMP_PATH, STARTS_VFS_PATH) != 0) {  // littlefs replaces the target; just in case
    ok = unlink(STARTS_VFS_PATH) == 0 && rename(TEMP_PATH, STARTS_VFS_PATH) == 0;
  }
  if (ok) {
    Serial.println("starts.csv: temperature column added.");
  } else {
    unlink(TEMP_PATH);
    Serial.println("ERROR: Cannot add the temperature column to starts.csv.");
  }
}

// Rebuilds the stats from the captured rows of starts.csv since the battery was fitted, and saves them.
void rebuildCrank() {
  resetCrank();
  FILE *file = filesystemReady ? fopen(STARTS_VFS_PATH, "r") : nullptr;
  if (file == nullptr) {
    saveCrank();
    return;
  }
  char line[128];
  unsigned added = 0;
  while (fgets(line, sizeof(line), file) != nullptr) {
    int year = 0, month = 0, day = 0;
    char type[12] = "";
    float before = NAN, min = NAN, after = NAN, temp = NAN;
    unsigned long belowMs = 0;
    // 2026-12-11T01:57:00+02:00,captured,12.26,9.13,4670,14.81,-6.5 (temperature may be empty)
    if (sscanf(line, "%4d-%2d-%2d%*[^,],%11[^,],%f,%f,%lu,%f,%f", &year, &month, &day, type, &before, &min,
               &belowMs, &after, &temp) >= 8 && strcmp(type, "captured") == 0 && month >= 1 && month <= 12 &&
        static_cast<uint32_t>(year * 10000 + month * 100 + day) >= batteryFitted) {
      crankAdd(static_cast<uint16_t>(year * 12 + month - 1), before, min, belowMs, after, temp);
      ++added;
    }
  }
  fclose(file);
  Serial.printf("Crank health rebuilt from %u logged starts.\n", added);
  saveCrank();
}

// Loads the stats; the first time, rebuilds them from starts.csv.
void loadCrank() {
  size_t length = sizeof(crank);
  if (storeReady && nvs_get_blob(store, "crank", &crank, &length) == ESP_OK && length == sizeof(crank) &&
      crank.magic == CRANK_MAGIC) {
    return;
  }
  rebuildCrank();
}

// "crank" object for /api/health.
void appendCrankJson(String &body) {
  const int healthScore = crankHealth();
  const char *grade = crankGrade(healthScore);
  body += ",\"crank\":{\"ref_starts\":";
  body += String(crank.refCount);
  body += ",\"ref_size\":";
  body += String(CRANK_REF_STARTS);
  body += ",\"ref_min\":";
  body += String(CRANK_MIN_REF);
  body += ",\"ref_drop_v\":";
  body += jsonNumber(crankRefDrop(), 2);
  body += ",\"ref_below_ms\":";
  body += jsonNumber(crankRefBelowMs(), 0);
  const float slope = crankTempSlope();
  body += ",\"temp_slope_v_c\":";
  body += jsonNumber(slope, 4);
  body += ",\"ref_drop_25_v\":";
  body += jsonNumber(std::isnan(slope) ? NAN : crankRefDrop25(), 2);
  body += ",\"temp_starts\":";
  body += String(crank.tempN);
  body += ",\"temp_span_c\":";
  body += crank.tempN ? String(crank.tempMax - crank.tempMin) : String("null");
  body += ",\"charging_v\":";
  body += String(batteryProfile().chargingV, 1);
  body += ",\"weak_v\":";
  body += String(weakCrankMv / 1000.0f, 1);
  body += ",\"score\":";
  body += healthScore >= 0 ? String(healthScore) : String("null");
  body += ",\"grade\":";
  body += grade ? String("\"") + grade + "\"" : String("null");
  body += ",\"months\":[";
  bool first = true;
  for (const CrankMonth &m : crank.months) {
    if (m.ym == 0 || m.starts == 0) {
      continue;
    }
    char row[160];
    const float avgTemp = m.temps ? m.sumTemp / m.temps : NAN;
    snprintf(row, sizeof(row), "%s{\"month\":\"%04u-%02u\",\"starts\":%u,\"avg_drop_v\":%.2f,\"min_v\":%.2f,\"avg_temp_c\":%s,\"avg_drop_25_v\":%s,\"avg_score\":",
             first ? "" : ",", m.ym / 12, m.ym % 12 + 1, m.starts, m.sumDrop / m.starts, m.minV,
             jsonNumber(avgTemp, 1).c_str(),
             jsonNumber(std::isnan(slope) || std::isnan(avgTemp) ? NAN : dropAt25(m.sumDrop / m.starts, avgTemp, slope), 2).c_str());
    body += row;
    body += m.scored ? String(lroundf(m.sumScore / m.scored)) : String("null");
    body += '}';
    first = false;
  }
  body += "]}";
}

void logStart(time_t when, const char *type, float before, float min, uint32_t belowMs, float after) {
  char timestamp[32];
  if (!formatCsvTimestamp(when, timestamp, sizeof(timestamp))) {
    return;
  }
  char beforeText[12] = "";
  char minText[12] = "";
  char belowText[12] = "";
  if (!std::isnan(before)) {
    snprintf(beforeText, sizeof(beforeText), "%.2f", before);
  }
  if (!std::isnan(min)) {
    snprintf(minText, sizeof(minText), "%.2f", min);
    snprintf(belowText, sizeof(belowText), "%lu", static_cast<unsigned long>(belowMs));
  }
  char tempText[12] = "";
  if (!std::isnan(batteryTempC)) {
    snprintf(tempText, sizeof(tempText), "%.1f", batteryTempC);
  }
  char row[128];
  snprintf(row, sizeof(row), "%s,%s,%s,%s,%s,%.2f,%s\n", timestamp, type, beforeText, minText,
           belowText, after, tempText);
  if (appendCsvRow(STARTS_VFS_PATH, STARTS_HEADER, row)) {
    Serial.print("Start logged: ");
    Serial.print(row);
  }
  rollDay(when);
  ++health.dayStarts;
  recordLastStart(when, before, min, after);
  struct tm local{};
  if (!std::isnan(min) && localtime_r(&when, &local) != nullptr) {
    const int score = crankAdd(static_cast<uint16_t>((local.tm_year + 1900) * 12 + local.tm_mon), before, min,
                               belowMs, after, batteryTempC);
    if (!saveCrank()) {
      Serial.println("ERROR: Cannot save crank health.");
    }
    if (score >= 0) {
      Serial.printf("Crank score %d; battery %d (%s).\n", score, crankHealth(), crankGrade(crankHealth()));
    }
  }
}

void serviceCrankEvents() {
  CrankEvent event{};
  while (crankQueue != nullptr && xQueueReceive(crankQueue, &event, 0) == pdTRUE) {
    lastCapturedStartMs = millis();
    capturedStartSeen = true;
    if (!clockReady() || !filesystemReady) {
      continue;
    }
    const time_t when = time(nullptr) - static_cast<time_t>(event.startedAgoMs / 1000);
    logStart(when, "captured", event.beforeMv / 1000.0f, event.minMv / 1000.0f, event.belowMs,
             event.afterMv / 1000.0f);
    saveHealth();
  }
}

void updateTrips(time_t now, float voltage, bool charging);

// ---- state of health and replacement forecast (NVS key "bhist") ----
// Monthly history since the battery was fitted: the resting voltage 2 h after a drive long enough to
// charge it fully (it falls as the battery loses capacity) and each parked period's drain (it rises
// with self-discharge). With the crank dips this gives a state of health from 0 to 100% and a
// forecast of when it reaches 0, comparing with the same month a year earlier once there is one,
// since cold alone lowers both.
constexpr uint8_t HIST_MONTHS = 24;
constexpr uint32_t HIST_MAGIC = 0xB4157001;
constexpr time_t FULL_CHARGE_S = 20 * 60;  // a drive this long counts as a full charge
struct HistMonth {
  uint16_t ym;  // year * 12 + month (0-11); 0 = unused
  uint16_t rests;
  uint16_t drains;
  float sumRestV;
  float sumDrain;  // V/day
};
struct History {
  uint32_t magic;
  HistMonth months[HIST_MONTHS];  // oldest first
};
History hist{};
RTC_DATA_ATTR int64_t chargeStartEpoch = 0;
RTC_DATA_ATTR bool restPending = false;  // waiting to record the rest voltage after a full charge

uint16_t monthOf(time_t when) {
  struct tm local{};
  return localtime_r(&when, &local) ? static_cast<uint16_t>((local.tm_year + 1900) * 12 + local.tm_mon) : 0;
}

uint16_t fittedMonth() {
  return batteryFitted ? static_cast<uint16_t>(batteryFitted / 10000 * 12 + batteryFitted / 100 % 100 - 1) : 0;
}

bool saveHistory() {
  esp_err_t result = nvs_set_blob(store, "bhist", &hist, sizeof(hist));
  if (result == ESP_OK) {
    result = nvs_commit(store);
  }
  return result == ESP_OK;
}

void loadHistory() {
  size_t length = sizeof(hist);
  if (!storeReady || nvs_get_blob(store, "bhist", &hist, &length) != ESP_OK || length != sizeof(hist) ||
      hist.magic != HIST_MAGIC) {
    hist = History{};
    hist.magic = HIST_MAGIC;
  }
}

// Drops months before the battery was fitted (all of them for a battery fitted today).
void trimHistory(bool all) {
  const uint16_t from = fittedMonth();
  for (HistMonth &m : hist.months) {
    if (all || m.ym < from) {
      m = HistMonth{};
    }
  }
  saveHistory();
}

HistMonth *histMonth(time_t when) {
  const uint16_t ym = monthOf(when);
  HistMonth *last = &hist.months[HIST_MONTHS - 1];
  if (ym == 0 || ym < last->ym) {
    return nullptr;
  }
  if (last->ym != ym) {
    memmove(&hist.months[0], &hist.months[1], sizeof(HistMonth) * (HIST_MONTHS - 1));
    *last = HistMonth{ym, 0, 0, 0, 0};
  }
  return last;
}

// Least-squares slope of value per month, over points (ym, value).
float slopePerMonth(const float *x, const float *y, uint8_t n) {
  double sx = 0, sy = 0, sxx = 0, sxy = 0;
  for (uint8_t i = 0; i < n; ++i) {
    sx += x[i];
    sy += y[i];
    sxx += x[i] * x[i];
    sxy += x[i] * y[i];
  }
  const double d = n * sxx - sx * sx;
  return n >= 2 && d > 0 ? static_cast<float>((n * sxy - sx * sy) / d) : NAN;
}

struct Indicator {
  float baseline = NAN, current = NAN, end = NAN;  // value when new, now, and at end of life
  float perMonth = NAN;                             // change per month towards the end (positive = worse)
  bool yearOnYear = false;
  int soh = -1;                                     // 0-100
  float months = NAN;                               // until end of life at this rate
};

// worse: +1 if a rising value is worse (dip depth), -1 if a falling one is (rest voltage).
void forecast(Indicator &ind, const uint16_t *ym, const float *value, uint8_t n, float worse) {
  if (n == 0 || std::isnan(ind.baseline) || (ind.end - ind.baseline) * worse <= 0) {
    return;
  }
  ind.current = value[n - 1];
  const float span = (ind.end - ind.baseline) * worse;
  ind.soh = static_cast<int>(lroundf(std::min(100.0f, std::max(0.0f, (ind.end - ind.current) * worse / span * 100))));
  for (uint8_t i = 0; i < n; ++i) {
    if (ym[i] == ym[n - 1] - 12) {  // same month a year earlier
      ind.perMonth = (ind.current - value[i]) * worse / 12;
      ind.yearOnYear = true;
    }
  }
  if (!ind.yearOnYear && n >= 3) {
    float x[HIST_MONTHS], y[HIST_MONTHS];
    const uint8_t first = n > 6 ? n - 6 : 0;
    for (uint8_t i = first; i < n; ++i) {
      x[i - first] = ym[i];
      y[i - first] = value[i];
    }
    ind.perMonth = slopePerMonth(x, y, n - first) * worse;
  }
  if (ind.soh == 0) {
    ind.months = 0;
  } else if (ind.perMonth > 0.0005f) {
    ind.months = (ind.end - ind.current) * worse / ind.perMonth;
  }
}

struct Soh {
  Indicator crank, rest;
  int score = -1;
  float months = NAN;
  bool early = false;  // forecast from a trend that may be seasonal
  const char *verdict = "collecting";  // collecting, ok, year, soon
};

float crankRefDrop();

Soh stateOfHealth() {
  Soh h;
  uint16_t ym[HIST_MONTHS];
  float value[HIST_MONTHS];
  uint8_t n = 0;
  const float slope = crankTempSlope();  // with it, dips are compared at 25 °C
  for (const CrankMonth &m : crank.months) {  // dips: 40% deeper than the reference is the end
    if (m.ym && m.starts >= 3) {
      ym[n] = m.ym;
      value[n++] = dropAt25(m.sumDrop / m.starts, m.temps ? m.sumTemp / m.temps : NAN, slope);
    }
  }
  if (crank.refCount >= CRANK_MIN_REF) {
    h.crank.baseline = std::isnan(slope) ? crankRefDrop() : crankRefDrop25();
    h.crank.end = h.crank.baseline * 1.4f;
    forecast(h.crank, ym, value, n, 1);
  }
  n = 0;
  for (const HistMonth &m : hist.months) {  // rest after a full charge: 70% charge is the end
    if (m.ym && m.rests >= 3) {
      ym[n] = m.ym;
      value[n++] = m.sumRestV / m.rests;
    }
  }
  if (n) {
    h.rest.baseline = value[0];
    h.rest.end = batteryProfile().restV[7];
    forecast(h.rest, ym, value, n, -1);
  }
  for (const Indicator *ind : {&h.crank, &h.rest}) {
    if (ind->soh >= 0) {
      h.score = h.score < 0 ? ind->soh : std::min(h.score, ind->soh);
    }
    if (!std::isnan(ind->months) && (std::isnan(h.months) || ind->months < h.months)) {
      h.months = ind->months;
      h.early = !ind->yearOnYear;
    }
  }
  const bool trend = !std::isnan(h.crank.perMonth) || !std::isnan(h.rest.perMonth);
  if (h.score >= 0 && trend) {
    // an early (possibly seasonal) trend alone doesn't call for a replacement within 6 months
    const bool soon = !std::isnan(h.months) && h.months <= 6 && (!h.early || h.score <= 25);
    h.verdict = soon ? "soon" : !std::isnan(h.months) && h.months <= 12 ? "year" : "ok";
  }
  return h;
}

void appendIndicatorJson(String &body, const char *name, const Indicator &ind, unsigned decimals) {
  body += ",\"";
  body += name;
  body += "\":{\"soh\":";
  body += ind.soh >= 0 ? String(ind.soh) : String("null");
  body += ",\"baseline\":";
  body += jsonNumber(ind.baseline, decimals);
  body += ",\"current\":";
  body += jsonNumber(ind.current, decimals);
  body += ",\"end\":";
  body += jsonNumber(ind.end, decimals);
  body += ",\"per_month\":";
  body += jsonNumber(ind.perMonth, 3);
  body += ",\"months\":";
  body += jsonNumber(ind.months, 0);
  body += ",\"year_on_year\":";
  body += ind.yearOnYear ? "true" : "false";
  body += '}';
}

// "soh" object for /api/health: state of health, forecast and the monthly history.
void appendSohJson(String &body) {
  const Soh h = stateOfHealth();
  body += ",\"soh\":{\"score\":";
  body += h.score >= 0 ? String(h.score) : String("null");
  body += ",\"months\":";
  body += jsonNumber(h.months, 0);
  body += ",\"early\":";
  body += h.early ? "true" : "false";
  body += ",\"verdict\":\"";
  body += h.verdict;
  body += '"';
  appendIndicatorJson(body, "crank", h.crank, 2);
  appendIndicatorJson(body, "rest", h.rest, 2);
  body += ",\"history\":[";
  bool first = true;
  for (const HistMonth &m : hist.months) {
    if (m.ym == 0) {
      continue;
    }
    char row[128];
    snprintf(row, sizeof(row), "%s{\"month\":\"%04u-%02u\",\"rests\":%u,\"rest_v\":%s,\"drains\":%u,\"drain_mv\":%s}",
             first ? "" : ",", m.ym / 12, m.ym % 12 + 1, m.rests, m.rests ? String(m.sumRestV / m.rests, 2).c_str() : "null",
             m.drains, m.drains ? String(m.sumDrain / m.drains * 1000, 0).c_str() : "null");
    body += row;
    first = false;
  }
  body += "]}";
}

// Low-voltage alert: on after 3 readings in a row below the warning level (a crank dip is one
// reading), off once a reading is 0.1 V above it or charging starts.
constexpr uint8_t LOW_ALERT_READINGS = 3;
RTC_DATA_ATTR uint8_t lowReadings = 0;
RTC_DATA_ATTR bool lowAlertOn = false;

RTC_DATA_ATTR float restLevel = NAN;       // last reading accepted as resting
RTC_DATA_ATTR int64_t restLoadSince = 0;   // readings have been under load since then; 0 = not
RTC_DATA_ATTR int64_t restLoadLast = 0;    // latest of those readings

// Whether a reading taken while rested is the battery's resting voltage, and not pulled down by a
// crank or by the car waking up (an SQ7 drops to about 12.1 V when unlocked).
// With no level to compare with, after a power loss, it waits as long as it does for a load.
bool isRestReading(time_t now, float voltage, bool cranking) {
  if (cranking) {
    return false;
  }
  if (std::isnan(restLevel) || voltage < restLevel - REST_LOAD_DROP_V) {
    const time_t gap = config.sleepSeconds + config.awakeSeconds + TRIP_END_S;
    if (restLoadSince == 0 || now < restLoadLast || now - restLoadLast > gap) {
      restLoadSince = now;  // the first one, or readings are missing in between
    }
    restLoadLast = now;
    if (now - restLoadSince < REST_LOAD_MAX_S) {
      return false;
    }
  }
  restLevel = voltage;
  restLoadSince = 0;
  return true;
}

// Called with every logged reading.
void updateHealth(float voltage) {
  const time_t now = time(nullptr);
  rollDay(now);
  const bool charging = isCharging(voltage);
  // A dip being measured, or measured but not logged yet. In this order: the sampler queues the
  // event before it clears crankBusy.
  const bool cranking = crankBusy.load() || (crankQueue != nullptr && uxQueueMessagesWaiting(crankQueue) > 0);
  const float warn = config.lowWarnMv / 1000.0f;
  if (charging || voltage >= warn + 0.1f) {
    lowReadings = 0;
    lowAlertOn = false;
  } else if (voltage < warn && lowReadings < LOW_ALERT_READINGS) {
    lowAlertOn = ++lowReadings >= LOW_ALERT_READINGS;
  }
  const uint32_t ripple = ripplePpMv.load();
  if (charging) {
    if (!health.charging) {
      // Charging began. If the dip wasn't captured, the start happened while asleep.
      // A dip still being measured will be logged as captured once its "after" reading is in.
      // After a pause too short to end a drive, the engine was running or the board was awake to
      // capture the restart.
      const int64_t pause = now - health.lastChargeEpoch;
      const bool sameDrive = pause >= 0 && pause < TRIP_END_S;
      const bool captured = cranking ||
                            (capturedStartSeen && millis() - lastCapturedStartMs < CAPTURED_START_WINDOW_MS);
      if (!captured && !sameDrive && filesystemReady) {
        logStart(now, "inferred", health.lastRestVoltage, NAN, 0, voltage);
      }
      const float rate = drainRate();
      if (!std::isnan(rate)) {
        health.previousDrain = rate;
        if (HistMonth *m = histMonth(now)) {
          ++m->drains;
          m->sumDrain += rate;
          saveHistory();
        }
      }
      resetDrain();
      if (!sameDrive) {
        health.chargeVoltage = voltage;
      }
      if (now - health.lastChargeEpoch > 600) {
        chargeStartEpoch = now;  // a new drive, not smart charging pausing below 13.2 V mid-drive
      }
      restPending = false;
    }
    health.lastChargeEpoch = now;
    if (std::isnan(health.chargeVoltage) || voltage > health.chargeVoltage) {
      health.chargeVoltage = voltage;
    }
    if (ripple > 0) {
      health.rippleMv = ripple;
    }
  } else if (!cranking) {
    health.lastRestVoltage = voltage;  // not a reading taken mid-crank
  }
  const bool stateChanged = charging != health.charging;
  if (!charging && health.charging && chargeStartEpoch && now - chargeStartEpoch >= FULL_CHARGE_S) {
    restPending = true;  // charging just ended after a long enough drive
  }
  health.charging = charging;

  if (isRested(now) && isRestReading(now, voltage, cranking)) {
    if (restPending) {  // first rested reading after a full charge
      restPending = false;
      if (HistMonth *m = histMonth(now)) {
        ++m->rests;
        m->sumRestV += restAt25(voltage);
        saveHistory();
      }
    }
    if (health.drainPoints == 0) {
      health.drainStartEpoch = now;
    }
    const double t = (now - health.drainStartEpoch) / 3600.0;
    if (t < 0 || t > 24 * 60) {
      resetDrain();  // clock jumped or the car stood for months
    } else {
      const double v = restAt25(voltage) - 12.0;  // a night's cooling would look like drain
      health.sumT += t;
      health.sumV += v;
      health.sumTT += t * t;
      health.sumTV += t * v;
      ++health.drainPoints;
      health.drainLastT = static_cast<float>(t);
    }
    if (ripple > 0) {
      health.noiseMv = std::isnan(health.noiseMv) ? ripple : health.noiseMv * 0.9f + ripple * 0.1f;
    }
    if (std::isnan(health.dayRestMin) || voltage < health.dayRestMin) {
      health.dayRestMin = voltage;
    }
  }
  if (std::isnan(health.dayMin) || voltage < health.dayMin) {
    health.dayMin = voltage;
  }
  if (std::isnan(health.dayMax) || voltage > health.dayMax) {
    health.dayMax = voltage;
  }
  health.daySum += voltage;
  ++health.dayCount;
  if (stateChanged) {
    saveHealth();
  }
  updateTrips(now, voltage, charging);
}

const char *batteryState(time_t now) {
  if (!voltageChecked || !voltagePresent) {
    return "unknown";
  }
  if (isCharging(lastVoltage)) {
    return "charging";
  }
  if (clockReady() && health.lastChargeEpoch != 0 && now - health.lastChargeEpoch < REST_SECONDS) {
    return "settling";
  }
  return "rested";
}

// Shared by /api/status and /api/health.
void appendBatteryJson(String &body) {
  const time_t now = time(nullptr);
  const char *state = batteryState(now);
  String soc = "null";
  String toFull = "null";
  String restRemaining = "null";
  if (strcmp(state, "settling") == 0) {
    restRemaining = String(static_cast<long>(health.lastChargeEpoch + REST_SECONDS - now));
  } else if (strcmp(state, "rested") == 0) {
    const float charge = stateOfCharge(lastVoltage);
    soc = String(charge, 0);
    if (batteryAh) {
      toFull = String((100.0f - charge) / 100.0f * batteryAh, 0);
    }
  }
  const BatteryProfile &profile = batteryProfile();
  body += "\"battery\":{\"temp_sensor\":";
  body += bmeAddress ? "true" : "false";
  body += ",\"temp_c\":";
  body += jsonNumber(batteryTempC, 1);
  body += ",\"air_temp_c\":";
  body += jsonNumber(airTempC, 1);
  body += ",\"type\":\"";
  body += profile.key;
  body += "\",\"type_label\":\"";
  body += profile.label;
  body += "\",\"capacity_ah\":";
  body += batteryAh ? String(batteryAh) : String("null");
  body += ",\"fitted\":";
  body += batteryFitted ? "\"" + formatDate(batteryFitted) + "\"" : String("null");
  const uint32_t today = todayDate();
  body += ",\"age_days\":";
  body += batteryFitted && today ? String(daysOf(today) - daysOf(batteryFitted)) : String("null");
  body += ",\"life_years\":[";
  body += String(profile.lifeMin);
  body += ',';
  body += String(profile.lifeMax);
  body += "],\"flat_v\":";
  body += String(profile.restV[1], 2);
  body += ",\"full_v\":";
  body += String(profile.restV[10], 2);
  body += ",\"state\":\"";
  body += state;
  body += "\",\"soc\":";
  body += soc;
  body += ",\"ah_to_full\":";
  body += toFull;
  body += ",\"rest_remaining_s\":";
  body += restRemaining;
  body += ",\"low_warning\":";
  body += voltageChecked && voltagePresent && !isCharging(lastVoltage) &&
                  lastVoltage * 1000 < config.lowWarnMv
              ? "true" : "false";
  body += ",\"low_warn_v\":";
  body += String(config.lowWarnMv / 1000.0f, 2);
  body += '}';
}

// ---- phone hotspot, clock sync and MQTT for Home Assistant ----
void appendTripsMqtt(String &body, time_t now);  // defined with the drives
void appendAlertsMqtt(String &body);             // defined with the drives
constexpr uint32_t HOTSPOT_TRY_MS = 20000;     // give up joining after this long...
constexpr uint32_t HOTSPOT_RETRY_MS = 120000;  // ...and try again this much later
constexpr uint32_t MQTT_RETRY_MS = 10000;
constexpr char DISCOVERY_PREFIX[] = "homeassistant";

WiFiClient mqttPlain;
WiFiClientSecure mqttSecure;
PubSubClient mqtt;
char deviceId[24] = "";
char stateTopic[64] = "";
char statusTopic[64] = "";
bool hotspotTrying = false;
uint32_t hotspotAttemptMs = 0;
bool ntpStarted = false;
std::atomic<bool> ntpSynced{false};
uint32_t mqttAttemptMs = 0;
bool mqttFirstAttempt = true;
// for the Settings tab
wl_status_t hotspotFailure = WL_IDLE_STATUS;  // why the last join attempt failed
uint32_t hotspotConnectedMs = 0;
time_t ntpLastSync = 0;
uint32_t mqttConnectedMs = 0;
uint32_t mqttLastPublishMs = 0;
bool mqttEverPublished = false;

void onNtpSync(struct timeval *) {
  ntpSynced.store(true);
}

void startHotspot() {
  if (!hotspotEnabled()) {
    return;
  }
  WiFi.setAutoReconnect(false);  // reconnect scans would disturb the board's own access point
  WiFi.begin(net.hotspotSsid, net.hotspotPassword[0] ? net.hotspotPassword : nullptr);
  hotspotTrying = true;
  hotspotAttemptMs = millis();
  Serial.printf("Joining phone hotspot %s.\n", net.hotspotSsid);
}

void serviceHotspot() {
  if (!hotspotEnabled() || !wifiReady) {
    return;
  }
  const uint32_t now = millis();
  if (WiFi.status() == WL_CONNECTED) {
    if (hotspotTrying) {
      hotspotTrying = false;
      hotspotFailure = WL_IDLE_STATUS;
      hotspotConnectedMs = now;
      Serial.printf("Hotspot connected, IP %s, also http://%s.local\n", WiFi.localIP().toString().c_str(), hostName);
    }
    if (!ntpStarted) {
      ntpStarted = true;
      sntp_set_time_sync_notification_cb(onNtpSync);
      configTzTime(TIMEZONE_RULES, "pool.ntp.org", "time.google.com");
    }
    return;
  }
  if (!hotspotTrying && hotspotConnectedMs != 0 && hotspotFailure == WL_IDLE_STATUS) {
    hotspotFailure = WL_CONNECTION_LOST;  // was connected and dropped: rejoin right away
    hotspotAttemptMs = now - HOTSPOT_RETRY_MS;
    Serial.println("Hotspot connection lost.");
  }
  if (hotspotTrying && now - hotspotAttemptMs >= HOTSPOT_TRY_MS) {
    hotspotTrying = false;
    hotspotFailure = WiFi.status();
    WiFi.disconnect(false);
    Serial.println("Hotspot not found; retrying later.");
  } else if (!hotspotTrying && now - hotspotAttemptMs >= HOTSPOT_RETRY_MS && !liveActive()) {
    startHotspot();
  }
}

// Called from the loop: the SNTP callback only raises a flag.
void serviceNtp() {
  if (!ntpSynced.exchange(false) || time(nullptr) < MIN_TIMESTAMP) {
    return;
  }
  const bool firstTime = !clockReady();
  clockWasSet = true;
  ntpLastSync = time(nullptr);
  if (!saveClock()) {
    loggingFailed = true;
    Serial.println("Logging stopped; clock checkpoint failed after NTP sync.");
    return;
  }
  if (firstTime) {
    Serial.println("Clock set from the internet.");
  }
}

// Last logged start, captured or inferred, for Home Assistant. Survives deep sleep.
RTC_DATA_ATTR time_t lastStartEpoch = 0;
RTC_DATA_ATTR float lastStartBefore = NAN;
RTC_DATA_ATTR float lastStartMin = NAN;
RTC_DATA_ATTR float weakStartMin = NAN;   // lowest voltage of the last captured start if weak, else NAN
RTC_DATA_ATTR float lastStartAfter = NAN;
bool mqttStatePending = false;
bool mqttDiscoveryPending = false;  // battery changed: announce the new device model

void recordLastStart(time_t when, float before, float min, float after) {
  lastStartEpoch = when;
  lastStartBefore = before;
  lastStartMin = min;
  if (!std::isnan(min)) {  // inferred starts have no dip data and leave the alert as it is
    weakStartMin = min * 1000 < weakCrankMv ? min : NAN;
  }
  lastStartAfter = after;
  mqttStatePending = true;
}

void appendJsonField(String &body, const char *name, const String &value) {
  if (body.length() > 1) {
    body += ',';
  }
  body += '"';
  body += name;
  body += "\":";
  body += value;
}

String jsonTimestamp(time_t when) {
  char text[32];
  if (when < MIN_TIMESTAMP || !formatCsvTimestamp(when, text, sizeof(text))) {
    return "null";
  }
  return String('"') + text + '"';
}

void publishDiscovery() {
  struct Entity {
    const char *component;
    const char *key;
    const char *name;
    const char *unit;
    const char *deviceClass;
    const char *stateClass;
    const char *icon;
    bool diagnostic;
  };
  static const Entity entities[] = {
      {"sensor", "voltage", "Voltage", "V", "voltage", "measurement", nullptr, false},
      {"sensor", "state", "State", nullptr, nullptr, nullptr, "mdi:car-battery", false},
      {"sensor", "soc", "State of charge", "%", "battery", "measurement", nullptr, false},
      {"sensor", "charge_peak", "Charging voltage (drive peak)", "V", "voltage", "measurement", nullptr, false},
      {"sensor", "drain", "Parked drain", "mV/d", nullptr, "measurement", "mdi:battery-arrow-down", false},
      {"sensor", "drain_ma", "Parked current (estimate)", "mA", "current", "measurement", nullptr, false},
      {"sensor", "today_min", "Lowest today", "V", "voltage", "measurement", nullptr, false},
      {"sensor", "today_max", "Highest today", "V", "voltage", "measurement", nullptr, false},
      {"sensor", "starts_today", "Starts today", nullptr, nullptr, "measurement", "mdi:engine", false},
      {"sensor", "last_start", "Last start", nullptr, "timestamp", nullptr, nullptr, false},
      {"sensor", "last_start_min", "Last start lowest voltage", "V", "voltage", "measurement", nullptr, false},
      {"sensor", "last_start_after", "Last start voltage after", "V", "voltage", "measurement", nullptr, false},
      {"sensor", "drives_week", "Drives this week", nullptr, nullptr, "measurement", "mdi:car", false},
      {"sensor", "short_drives_week", "Short drives this week", nullptr, nullptr, "measurement", "mdi:car-clock", false},
      {"sensor", "last_drive_min", "Last drive", "min", "duration", "measurement", nullptr, false},
      {"sensor", "park_check", "After parking", nullptr, nullptr, nullptr, "mdi:sleep", false},
      {"sensor", "park_drain", "Fall 3-8 h after parking", "mV/h", nullptr, "measurement", "mdi:battery-arrow-down-outline", false},
      {"binary_sensor", "alert_low_voltage", "Low voltage alert", nullptr, "problem", nullptr, nullptr, false},
      {"binary_sensor", "alert_weak_crank", "Weak crank alert", nullptr, "problem", nullptr, nullptr, false},
      {"binary_sensor", "alert_parked_drain", "Parked drain alert", nullptr, "problem", nullptr, nullptr, false},
      {"binary_sensor", "alert_charging", "Charging fault alert", nullptr, "problem", nullptr, nullptr, false},
      {"binary_sensor", "alert_replace", "Replacement due alert", nullptr, "problem", nullptr, nullptr, false},
      {"sensor", "temperature", "Battery temperature (estimate)", "\u00b0C", "temperature", "measurement", nullptr, false},
      {"sensor", "air_temperature", "Air temperature", "\u00b0C", "temperature", "measurement", nullptr, false},
      {"sensor", "soh", "State of health", "%", nullptr, "measurement", "mdi:battery-heart-variant", false},
      {"sensor", "replace_forecast", "Replacement forecast", nullptr, nullptr, nullptr, "mdi:calendar-alert", false},
      {"sensor", "alerts", "Alerts", nullptr, nullptr, nullptr, "mdi:alert-outline", false},
      {"sensor", "crank_score", "Cranking score", nullptr, nullptr, "measurement", "mdi:engine-outline", false},
      {"sensor", "crank_health", "Cranking health", nullptr, nullptr, nullptr, "mdi:car-battery", false},
      {"sensor", "battery_fitted", "Battery fitted", nullptr, "date", nullptr, nullptr, false},
      {"sensor", "battery_age", "Battery age", "years", nullptr, "measurement", "mdi:calendar-clock", false},
      {"sensor", "firmware", "Firmware", nullptr, nullptr, nullptr, "mdi:chip", true},
      {"sensor", "updated", "Last reading", nullptr, "timestamp", nullptr, nullptr, true},
      {"sensor", "rssi", "Hotspot signal", "dBm", "signal_strength", "measurement", nullptr, true},
      {"binary_sensor", "online", "Awake", nullptr, "connectivity", nullptr, nullptr, true},
  };
  // Entity ids like sensor.audi_sq7_battery_voltage (unnamed: sensor.car_battery_voltage). Home Assistant
  // uses default_entity_id only when it first creates an entity; later renames keep the old id.
  char objectPrefix[CAR_NAME_MAX + 1];
  copyText(objectPrefix, sizeof(objectPrefix), carSlug);
  for (char *p = objectPrefix; *p; ++p) {
    if (*p == '-') {
      *p = '_';
    }
  }
  // Device model names the battery, e.g. "AGM 105 Ah".
  char model[48];
  if (batteryAh) {
    snprintf(model, sizeof(model), "%s %u Ah", batteryProfile().label, batteryAh);
  } else {
    snprintf(model, sizeof(model), "%s battery", batteryProfile().label);
  }
  char topic[128];
  char payload[768];
  for (const Entity &e : entities) {
    if (bmeAddress == 0 && strstr(e.key, "temperature")) {
      continue;  // no sensor on this board
    }
    snprintf(topic, sizeof(topic), "%s/%s/%s/%s/config", DISCOVERY_PREFIX, e.component, deviceId, e.key);
    int n = snprintf(payload, sizeof(payload),
                     "{\"name\":\"%s\",\"unique_id\":\"%s_%s\",\"default_entity_id\":\"%s.%s_battery_%s\"",
                     e.name, deviceId, e.key, e.component, objectPrefix, e.key);
    if (strcmp(e.key, "online") == 0) {
      n += snprintf(payload + n, sizeof(payload) - n,
                    ",\"state_topic\":\"%s\",\"payload_on\":\"online\",\"payload_off\":\"offline\"",
                    statusTopic);
    } else {
      n += snprintf(payload + n, sizeof(payload) - n,
                    ",\"state_topic\":\"%s\",\"value_template\":\"{{ value_json.%s }}\"", stateTopic, e.key);
    }
    if (strncmp(e.key, "alert_", 6) == 0) {  // attribute "detail" carries the reason for notifications
      n += snprintf(payload + n, sizeof(payload) - n,
                    ",\"json_attributes_topic\":\"%s\",\"json_attributes_template\":"
                    "\"{{ {'detail': value_json.%s_text} | tojson }}\"", stateTopic, e.key);
    }
    if (e.unit) n += snprintf(payload + n, sizeof(payload) - n, ",\"unit_of_measurement\":\"%s\"", e.unit);
    if (e.deviceClass) n += snprintf(payload + n, sizeof(payload) - n, ",\"device_class\":\"%s\"", e.deviceClass);
    if (e.stateClass) n += snprintf(payload + n, sizeof(payload) - n, ",\"state_class\":\"%s\"", e.stateClass);
    if (e.icon) n += snprintf(payload + n, sizeof(payload) - n, ",\"icon\":\"%s\"", e.icon);
    if (e.diagnostic) n += snprintf(payload + n, sizeof(payload) - n, ",\"entity_category\":\"diagnostic\"");
    n += snprintf(payload + n, sizeof(payload) - n,
                  ",\"device\":{\"identifiers\":[\"%s\"],\"name\":\"%s battery\","
                  "\"manufacturer\":\"DIY ESP32-C3 monitor\",\"model\":\"%s\"}}",
                  deviceId, carName[0] ? carName : "Car", model);
    if (n >= static_cast<int>(sizeof(payload)) || !mqtt.publish(topic, payload, true)) {
      Serial.printf("ERROR: MQTT discovery for %s failed.\n", e.key);
    }
  }
}

void publishState() {
  if (!voltageChecked || !voltagePresent) {
    return;
  }
  const time_t now = time(nullptr);
  const char *state = batteryState(now);
  const float drain = drainRate();
  String body = "{";
  appendJsonField(body, "car", String("\"") + carName + "\"");
  appendJsonField(body, "voltage", String(lastVoltage, 3));
  appendJsonField(body, "state", String('"') + state + '"');
  appendJsonField(body, "soc", strcmp(state, "rested") == 0 ? String(stateOfCharge(lastVoltage), 0) : String("null"));
  appendJsonField(body, "charge_peak", jsonNumber(health.chargeVoltage, 2));
  appendJsonField(body, "temperature", jsonNumber(batteryTempC, 1));
  appendJsonField(body, "air_temperature", jsonNumber(airTempC, 1));
  appendJsonField(body, "drain", std::isnan(drain) ? String("null") : String(drain * 1000.0f, 0));
  appendJsonField(body, "drain_ma", jsonNumber(drainMilliamps(drain), 0));
  appendJsonField(body, "today_min", jsonNumber(health.dayMin, 3));
  appendJsonField(body, "today_max", jsonNumber(health.dayMax, 3));
  appendJsonField(body, "starts_today", String(health.dayStarts));
  appendJsonField(body, "last_start", jsonTimestamp(lastStartEpoch));
  appendJsonField(body, "last_start_before", jsonNumber(lastStartBefore, 2));
  appendJsonField(body, "last_start_min", jsonNumber(lastStartMin, 2));
  appendJsonField(body, "last_start_after", jsonNumber(lastStartAfter, 2));
  appendTripsMqtt(body, now);
  appendAlertsMqtt(body);
  const uint32_t today = todayDate();
  appendJsonField(body, "battery_fitted", batteryFitted ? "\"" + formatDate(batteryFitted) + "\"" : String("null"));
  appendJsonField(body, "battery_age", batteryFitted && today
                  ? String((daysOf(today) - daysOf(batteryFitted)) / 365.25f, 1) : String("null"));
  const Soh soh = stateOfHealth();
  appendJsonField(body, "soh", soh.score >= 0 ? String(soh.score) : String("null"));
  const char *forecastText = strcmp(soh.verdict, "soon") == 0 ? "Within about 6 months" :
                             strcmp(soh.verdict, "year") == 0 ? "Within about a year" :
                             strcmp(soh.verdict, "ok") == 0 ? "Not within a year" : "Collecting data";
  appendJsonField(body, "replace_forecast", String("\"") + forecastText + "\"");
  const int crankScoreNow = crankHealth();
  appendJsonField(body, "crank_score", crankScoreNow >= 0 ? String(crankScoreNow) : String("null"));
  const char *grade = crankGrade(crankScoreNow);
  appendJsonField(body, "crank_health",
                  String("\"") + (grade == nullptr ? "learning" : strcmp(grade, "good") == 0 ? "Good" :
                                   strcmp(grade, "weak") == 0 ? "Weak" : "Replace soon") + "\"");
  appendJsonField(body, "firmware", "\"" FIRMWARE_VERSION "\"");
  appendJsonField(body, "updated", clockReady() ? jsonTimestamp(now) : String("null"));
  appendJsonField(body, "rssi", String(WiFi.RSSI()));
  body += '}';
  if (mqtt.publish(stateTopic, body.c_str(), true)) {
    mqttStatePending = false;
    mqttLastPublishMs = millis();
    mqttEverPublished = true;
  }
}

void serviceMqtt() {
  if (!mqttEnabled() || !wifiReady || WiFi.status() != WL_CONNECTED) {
    return;
  }
  if (!mqtt.connected()) {
    const uint32_t now = millis();
    if (!mqttFirstAttempt && now - mqttAttemptMs < MQTT_RETRY_MS) {
      return;
    }
    mqttFirstAttempt = false;
    mqttAttemptMs = now;
    if (!mqtt.connect(deviceId, net.mqttUser[0] ? net.mqttUser : nullptr,
                      net.mqttPassword[0] ? net.mqttPassword : nullptr, statusTopic, 0, true,
                      "offline")) {
      Serial.printf("MQTT connect to %s:%u failed (state %d).\n", net.mqttHost, net.mqttPort, mqtt.state());
      return;
    }
    mqttConnectedMs = now;
    Serial.println("MQTT connected.");
    mqtt.publish(statusTopic, "online", true);
    publishDiscovery();
    mqttDiscoveryPending = false;
    mqttStatePending = true;
  }
  mqtt.loop();
  if (mqttDiscoveryPending) {
    publishDiscovery();
    mqttDiscoveryPending = false;
  }
  if (mqttStatePending) {
    publishState();
  }
}

void setupMqtt() {
  if (!mqttEnabled()) {
    return;
  }
  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(deviceId, sizeof(deviceId), "car_battery_%02x%02x%02x", mac[3], mac[4], mac[5]);
  snprintf(stateTopic, sizeof(stateTopic), "%s/%s/state", MQTT_BASE_TOPIC, deviceId);
  snprintf(statusTopic, sizeof(statusTopic), "%s/%s/status", MQTT_BASE_TOPIC, deviceId);
  if (net.mqttTls) {
#ifdef MQTT_CA_CERT
    mqttSecure.setCACert(MQTT_CA_CERT);
#else
    mqttSecure.setInsecure();  // encrypted, but the server certificate is not checked
#endif
    mqttSecure.setHandshakeTimeout(10);
    mqttSecure.setTimeout(5);
    mqtt.setClient(mqttSecure);
  } else {
    mqttPlain.setTimeout(5);
    mqtt.setClient(mqttPlain);
  }
  mqtt.setServer(net.mqttHost, net.mqttPort);
  mqtt.setBufferSize(3072);  // the state with all alert texts can pass 2 KB
  mqtt.setSocketTimeout(5);
  mqtt.setKeepAlive(30);
}

// Sends the latest reading and marks the board offline before deep sleep.
void stopMqtt() {
  if (!mqttEnabled() || !mqtt.connected()) {
    return;
  }
  if (mqttStatePending) {
    publishState();
  }
  mqtt.publish(statusTopic, "offline", true);
  mqtt.loop();
  mqtt.disconnect();
  delay(100);  // let the TCP stack send the last packets
}

// ---- drives and the parked period ----
// A drive is a charging period. Its start comes from the crank when one was captured; the
// board stays awake while the engine runs, so its end is accurate to one reading.
// After a drive, hourly average voltages show whether the car went to sleep.

void saveTrips() {
  if (!storeReady) {
    return;
  }
  esp_err_t result = nvs_set_blob(store, "trips", &trips, sizeof(trips));
  if (result == ESP_OK) {
    result = nvs_commit(store);
  }
  if (result != ESP_OK) {
    Serial.printf("ERROR: Cannot save drives (%d).\n", result);
  }
}

void resetTrips() {
  trips = {};
  trips.magic = TRIPS_MAGIC;
  trips.prevSettledH = NAN;
  trips.prevEarlyMvH = NAN;
}

void loadTrips() {
  if (trips.magic == TRIPS_MAGIC) {
    return;  // kept in RTC memory through deep sleep
  }
  TripState stored{};
  size_t length = sizeof(stored);
  if (storeReady && nvs_get_blob(store, "trips", &stored, &length) == ESP_OK &&
      length == sizeof(stored) && stored.magic == TRIPS_MAGIC) {
    trips = stored;
  } else {
    resetTrips();
  }
}

// Clears the drive history and the parked profile, keeping a drive in progress.
void clearTripHistory() {
  const TripState current = trips;
  resetTrips();
  trips.open = current.open;
  trips.start = current.start;
  trips.lastCharge = current.lastCharge;
  trips.peak = current.peak;
  trips.before = current.before;
  trips.sum = current.sum;
  trips.count = current.count;
  saveTrips();
}

struct ParkAnalysis {
  float settledH;   // hours after parking when the hourly fall dropped under PARK_SETTLED_MV_H
  float earlyMvH;   // fall rate 3-8 h after parking, mV/h (positive = falling)
  int hours;        // hours with data so far
  bool levelled;    // two small hourly falls in a row within PARK_LEVEL_FIRST_H to PARK_LEVEL_LAST_H
};

ParkAnalysis analysePark() {
  ParkAnalysis a{NAN, NAN, 0, false};
  if (trips.parkStart == 0) {
    return a;
  }
  float avg[PARK_HOURS];
  for (int h = 0; h < PARK_HOURS; ++h) {
    avg[h] = trips.hourCount[h] ? trips.hourSum[h] / trips.hourCount[h] : NAN;
    if (trips.hourCount[h]) {
      a.hours = h + 1;
    }
  }
  // settled: from this hour on, two hourly falls in a row are small
  for (int h = 1; h + 2 < PARK_HOURS; ++h) {
    if (std::isnan(avg[h]) || std::isnan(avg[h + 1]) || std::isnan(avg[h + 2])) {
      continue;
    }
    if ((avg[h] - avg[h + 1]) * 1000 < PARK_SETTLED_MV_H &&
        (avg[h + 1] - avg[h + 2]) * 1000 < PARK_SETTLED_MV_H) {
      if (std::isnan(a.settledH)) {
        a.settledH = h;
      }
      a.levelled = a.levelled || (h >= PARK_LEVEL_FIRST_H && h <= PARK_LEVEL_LAST_H);
    }
  }
  // early fall: least squares over the hourly averages from 3 h to 8 h
  double n = 0, st = 0, sv = 0, stt = 0, stv = 0;
  int first = -1, last = -1;
  for (int h = 3; h <= 8; ++h) {
    if (std::isnan(avg[h])) {
      continue;
    }
    const double t = h + 0.5;
    n += 1;
    st += t;
    sv += avg[h];
    stt += t * t;
    stv += t * avg[h];
    if (first < 0) {
      first = h;
    }
    last = h;
  }
  const double denominator = n * stt - st * st;
  if (n >= 3 && last - first >= 3 && denominator > 0) {
    a.earlyMvH = static_cast<float>(-(n * stv - st * sv) / denominator * 1000.0);
  }
  return a;
}

// "ok", "awake" or nullptr (too early to tell). After a long drive the surface charge can fade
// faster than PARK_AWAKE_MV_H in a sleeping car too, but then the voltage levels off.
const char *parkVerdict(const ParkAnalysis &a) {
  if (std::isnan(a.earlyMvH)) {
    return nullptr;
  }
  if (a.earlyMvH <= PARK_AWAKE_MV_H) {
    return "ok";
  }
  if (a.earlyMvH > PARK_STEEP_MV_H) {
    return a.hours > 9 ? "awake" : nullptr;  // hours 3 to 8 are complete; the first ones fall fastest
  }
  if (a.levelled) {
    return "ok";
  }
  return a.hours > PARK_LEVEL_LAST_H + 3 ? "awake" : nullptr;  // the last hour looked at is complete
}

// Charging verdict from the highest reading of the current or last drive; nullptr if none yet.
const char *chargeVerdict() {
  const float peak = health.chargeVoltage;
  float low, high;
  chargeLimits(low, high);
  return std::isnan(peak) ? nullptr : peak < low ? "low" : peak > high ? "high" : "ok";
}

// Drain at least twice that of the previous parked period, and clearly above it.
bool drainElevated(float drain) {
  return !std::isnan(drain) && !std::isnan(health.previousDrain) && drain > 0.05f &&
         drain > health.previousDrain * 2 && drain > health.previousDrain + 0.03f;
}

// ---- alerts: low voltage, weak crank, high parked drain, charging fault ----
// Each stays on while its cause lasts, so Home Assistant notifies once when it turns on.
struct Alerts {
  bool low = false, crank = false, drain = false, charging = false, replace = false;
  char low_text[48] = "", crank_text[48] = "", drain_text[64] = "", charging_text[64] = "", replace_text[80] = "";
};

Alerts currentAlerts() {
  Alerts a;
  a.low = lowAlertOn && voltagePresent;
  if (a.low) {
    snprintf(a.low_text, sizeof(a.low_text), "Low voltage: %.2f V", lastVoltage);
  }
  a.crank = !std::isnan(weakStartMin);
  if (a.crank) {
    snprintf(a.crank_text, sizeof(a.crank_text), "Weak crank: dipped to %.2f V", weakStartMin);
  }
  const ParkAnalysis park = analysePark();
  const char *parked = trips.open ? nullptr : parkVerdict(park);
  const float drain = drainRate();
  if (parked && strcmp(parked, "awake") == 0) {
    a.drain = true;
    snprintf(a.drain_text, sizeof(a.drain_text), "Parked drain: falling %.0f mV/h after parking",
             park.earlyMvH);
  } else if (drainElevated(drain)) {
    a.drain = true;
    snprintf(a.drain_text, sizeof(a.drain_text), "Parked drain: %.0f mV/day, twice the last", drain * 1000);
  }
  // Too high counts at once; too low only once the drive is over, as the peak starts low.
  const char *verdict = chargeVerdict();
  if (verdict && (strcmp(verdict, "high") == 0 || (strcmp(verdict, "low") == 0 && !health.charging))) {
    a.charging = true;
    snprintf(a.charging_text, sizeof(a.charging_text), "Charging %s: drive peak %.2f V",
             strcmp(verdict, "low") == 0 ? "low" : "too high", health.chargeVoltage);
  } else if (batteryProfile().flat && health.charging && batteryTempC < 0) {  // false for NAN
    a.charging = true;
    snprintf(a.charging_text, sizeof(a.charging_text), "Charging lithium below 0 \u00b0C (about %.0f \u00b0C)",
             batteryTempC);
  }
  const Soh soh = stateOfHealth();
  if (strcmp(soh.verdict, "soon") == 0) {
    a.replace = true;
    snprintf(a.replace_text, sizeof(a.replace_text), "Replace soon: health %d%%, likely within %s",
             soh.score, soh.months < 1 ? "weeks" : soh.months <= 3 ? "about 3 months" : "about 6 months");
  }
  return a;
}

void appendAlertsMqtt(String &body) {
  const Alerts a = currentAlerts();
  String all;
  for (const char *text : {a.low_text, a.crank_text, a.drain_text, a.charging_text, a.replace_text}) {
    if (*text) {
      all += all.length() ? "; " : "";
      all += text;
    }
  }
  auto flag = [&](const char *key, bool on, const char *text) {
    appendJsonField(body, key, on ? "\"ON\"" : "\"OFF\"");
    appendJsonField(body, (String(key) + "_text").c_str(), String("\"") + text + "\"");
  };
  flag("alert_low_voltage", a.low, a.low_text);
  flag("alert_weak_crank", a.crank, a.crank_text);
  flag("alert_parked_drain", a.drain, a.drain_text);
  flag("alert_charging", a.charging, a.charging_text);
  flag("alert_replace", a.replace, a.replace_text);
  appendJsonField(body, "alerts", String("\"") + (all.length() ? all : String("none")) + "\"");
}

// "alerts": list of active alert texts, for the dashboard.
void appendAlertsJson(String &body) {
  const Alerts a = currentAlerts();
  body += ",\"alerts\":[";
  bool first = true;
  for (const char *text : {a.low_text, a.crank_text, a.drain_text, a.charging_text, a.replace_text}) {
    if (*text) {
      body += first ? "\"" : ",\"";
      body += text;
      body += '"';
      first = false;
    }
  }
  body += ']';
}

void closeTrip() {
  const time_t end = trips.lastCharge;
  const uint32_t minutes = static_cast<uint32_t>(std::max<int64_t>(0, end - trips.start) + 30) / 60;
  const bool charger = end - trips.start > CHARGER_S;
  char timestamp[32];
  if (filesystemReady && formatCsvTimestamp(trips.start, timestamp, sizeof(timestamp))) {
    char before[12] = "";
    if (!std::isnan(trips.before)) {
      snprintf(before, sizeof(before), "%.2f", trips.before);
    }
    char row[112];
    snprintf(row, sizeof(row), "%s,%s,%lu,%.2f,%.2f,%s\n", timestamp, charger ? "charger" : "drive",
             static_cast<unsigned long>(minutes), trips.peak,
             trips.count ? trips.sum / trips.count : trips.peak, before);
    if (appendCsvRow(TRIPS_VFS_PATH, TRIPS_HEADER, row)) {
      Serial.print("Drive logged: ");
      Serial.print(row);
    }
  }
  TripRecord &record = trips.recent[trips.recentNext];
  record.start = trips.start;
  record.minutes = static_cast<uint16_t>(std::min<uint32_t>(minutes, 65535));
  record.charger = charger;
  trips.recentNext = (trips.recentNext + 1) % TRIP_HISTORY;
  if (trips.recentCount < TRIP_HISTORY) {
    ++trips.recentCount;
  }
  trips.open = false;
  trips.parkStart = end;  // the parked period starts where charging stopped
  memset(trips.hourSum, 0, sizeof(trips.hourSum));
  memset(trips.hourCount, 0, sizeof(trips.hourCount));
  mqttStatePending = true;
  saveTrips();
}

// Logs the parked period that a new drive just ended, if it lasted 3 h or more.
void logParkedPeriod(time_t now, const ParkAnalysis &park) {
  char timestamp[32];
  const float parkedH = (now - trips.parkStart) / 3600.0f;
  if (!filesystemReady || trips.parkStart == 0 || parkedH < 3 || park.hours < 3 ||
      !formatCsvTimestamp(trips.parkStart, timestamp, sizeof(timestamp))) {
    return;
  }
  char hourly[24 * 6 + 1] = "";
  size_t used = 0;
  float first = NAN, lowest = NAN;
  for (int h = 0; h < PARK_HOURS; ++h) {
    if (trips.hourCount[h] == 0) {
      if (h < 24) {
        used += snprintf(hourly + used, sizeof(hourly) - used, h ? ";" : "");
      }
      continue;
    }
    const float v = trips.hourSum[h] / trips.hourCount[h];
    first = std::isnan(first) ? v : first;
    lowest = std::isnan(lowest) ? v : std::min(lowest, v);
    if (h < 24) {
      used += snprintf(hourly + used, sizeof(hourly) - used, "%s%.2f", h ? ";" : "", v);
    }
  }
  const char *verdict = parkVerdict(park);
  char settled[8] = "", early[12] = "";
  if (!std::isnan(park.settledH)) {
    snprintf(settled, sizeof(settled), "%.0f", park.settledH);
  }
  if (!std::isnan(park.earlyMvH)) {
    snprintf(early, sizeof(early), "%.1f", park.earlyMvH);
  }
  char row[256];
  snprintf(row, sizeof(row), "%s,%.1f,%s,%s,%s,%.2f,%.2f,%s\n", timestamp, parkedH, settled, early,
           verdict ? (strcmp(verdict, "ok") == 0 ? "asleep" : "awake") : "", first, lowest, hourly);
  if (appendCsvRow(PARK_VFS_PATH, PARK_HEADER, row)) {
    Serial.print("Parked period logged: ");
    Serial.print(row);
  }
}

// Called with every logged reading, after the health update.
void updateTrips(time_t now, float voltage, bool charging) {
  const time_t gap = config.sleepSeconds + config.awakeSeconds + TRIP_END_S;
  if (trips.open && (charging ? now - trips.lastCharge > gap : now - trips.lastCharge >= TRIP_END_S)) {
    closeTrip();  // charging stopped, or a gap longer than one sleep cycle hides a stop
  }
  if (charging) {
    if (!trips.open) {
      const ParkAnalysis park = analysePark();
      if (park.hours > 0) {
        trips.prevSettledH = park.settledH;
        trips.prevEarlyMvH = park.earlyMvH;
      }
      logParkedPeriod(now, park);
      trips.parkStart = 0;
      trips.open = true;
      const bool fromCrank = lastStartEpoch != 0 && now >= lastStartEpoch && now - lastStartEpoch < 180;
      trips.start = fromCrank ? lastStartEpoch : now;
      trips.before = fromCrank && !std::isnan(lastStartBefore) ? lastStartBefore : health.lastRestVoltage;
      trips.peak = voltage;
      trips.sum = 0;
      trips.count = 0;
      saveTrips();
    }
    trips.lastCharge = now;
    trips.peak = std::max(trips.peak, voltage);
    trips.sum += voltage;
    ++trips.count;
  } else if (!trips.open && trips.parkStart != 0 && !crankBusy.load()) {
    const time_t since = now - trips.parkStart;
    if (since >= 0 && since < PARK_HOURS * 3600) {
      const int hour = static_cast<int>(since / 3600);
      trips.hourSum[hour] += voltage;
      ++trips.hourCount[hour];
    }
  }
}

// Stay awake while the engine runs, so the drive's end and any restarts are seen.
bool holdAwakeForDrive(time_t now) {
  return trips.open && now - trips.start < TRIP_HOLD_MAX_S && now - trips.lastCharge < TRIP_END_S + 60;
}

struct WeekStats {
  uint32_t drives, shortDrives, minutes, longest;
};

WeekStats weekStats(time_t now) {
  WeekStats w{0, 0, 0, 0};
  for (int i = 0; i < trips.recentCount; ++i) {
    const TripRecord &r = trips.recent[i];
    if (r.charger || r.start > now || now - r.start >= 7 * 86400) {
      continue;
    }
    ++w.drives;
    w.minutes += r.minutes;
    w.longest = std::max<uint32_t>(w.longest, r.minutes);
    if (r.minutes < SHORT_TRIP_MIN) {
      ++w.shortDrives;
    }
  }
  return w;
}

// Mostly short drives and none long enough to recharge what the starts took.
bool mostlyShort(const WeekStats &w) {
  return w.drives >= 3 && w.shortDrives * 2 >= w.drives && w.longest < 30;
}

const TripRecord *lastTrip() {
  return trips.recentCount ? &trips.recent[(trips.recentNext + TRIP_HISTORY - 1) % TRIP_HISTORY] : nullptr;
}

// Drive and parking fields of the MQTT state.
void appendTripsMqtt(String &body, time_t now) {
  const WeekStats w = weekStats(now);
  const TripRecord *last = lastTrip();
  const ParkAnalysis park = analysePark();
  const char *verdict = parkVerdict(park);
  appendJsonField(body, "drives_week", String(w.drives));
  appendJsonField(body, "short_drives_week", String(w.shortDrives));
  appendJsonField(body, "mostly_short", mostlyShort(w) ? "true" : "false");
  appendJsonField(body, "last_drive_min", last ? String(last->minutes) : String("null"));
  appendJsonField(body, "park_check", String("\"") +
                  (trips.open ? "driving" : verdict ? (strcmp(verdict, "ok") == 0 ? "asleep" : "awake") : "collecting") + "\"");
  appendJsonField(body, "park_drain", jsonNumber(park.earlyMvH, 1));
}

// "drives" and "parked" objects for /api/health.
void appendTripsJson(String &body, time_t now) {
  const WeekStats w = weekStats(now);
  const TripRecord *last = lastTrip();
  body += ",\"drives\":{\"driving_now\":";
  body += trips.open ? "true" : "false";
  body += ",\"current_min\":";
  body += trips.open ? String(static_cast<long>((now - trips.start) / 60)) : String("null");
  body += ",\"week\":{\"count\":";
  body += String(w.drives);
  body += ",\"short\":";
  body += String(w.shortDrives);
  body += ",\"minutes\":";
  body += String(w.minutes);
  body += ",\"longest_min\":";
  body += String(w.longest);
  body += "},\"mostly_short\":";
  body += mostlyShort(w) ? "true" : "false";
  body += ",\"short_min\":";
  body += String(SHORT_TRIP_MIN);
  body += ",\"last\":";
  if (last) {
    body += "{\"start\":";
    body += jsonTimestamp(last->start);
    body += ",\"minutes\":";
    body += String(last->minutes);
    body += ",\"charger\":";
    body += last->charger ? "true" : "false";
    body += '}';
  } else {
    body += "null";
  }
  const ParkAnalysis park = analysePark();
  const char *verdict = parkVerdict(park);
  body += "},\"parked\":{\"since_s\":";
  body += trips.parkStart && !trips.open ? String(static_cast<long>(now - trips.parkStart)) : String("null");
  body += ",\"hours\":[";
  for (int h = 0; h < park.hours; ++h) {
    if (h) {
      body += ',';
    }
    body += trips.hourCount[h] ? String(trips.hourSum[h] / trips.hourCount[h], 3) : String("null");
  }
  body += "],\"settled_h\":";
  body += jsonNumber(park.settledH, 0);
  body += ",\"early_mv_h\":";
  body += jsonNumber(park.earlyMvH, 1);
  body += ",\"verdict\":";
  body += verdict ? String("\"") + verdict + "\"" : String("null");
  body += ",\"awake_mv_h\":";
  body += String(PARK_AWAKE_MV_H, 0);
  body += ",\"previous\":{\"settled_h\":";
  body += jsonNumber(trips.prevSettledH, 0);
  body += ",\"early_mv_h\":";
  body += jsonNumber(trips.prevEarlyMvH, 1);
  body += "}}";
}

// ---- firmware updates from GitHub releases ----
// While the phone hotspot gives internet, the board asks github.com which release is the
// latest (the redirect of /releases/latest names its tag) and installs its firmware.bin.
// TLS is checked against the roots in github_roots.h. Only release builds update themselves.
constexpr uint16_t OTA_INTERVAL_DEFAULT_H = 6;
constexpr Range OTA_INTERVAL_RANGE_H = {1, 168};  // 1 hour to 1 week
uint16_t otaIntervalH = OTA_INTERVAL_DEFAULT_H;     // NVS key "ota_h"
constexpr uint32_t OTA_RETRY_MS = 10 * 60 * 1000;  // after a failed automatic check
RTC_DATA_ATTR time_t otaLastCheck = 0;
char otaLatest[32] = "";          // latest release tag, "" until checked
const char *otaStatus = "idle";   // idle, checking, up_to_date, available, installing, failed
String otaMessage;
time_t otaCheckedEpoch = 0;
uint32_t otaFailedMs = 0;
bool otaFailed = false;
bool otaCheckRequested = false;
bool otaInstallRequested = false;
uint32_t restartAtMs = 0;         // 0 = no restart planned

struct Version {
  int major, minor, patch;
  bool valid;
};

Version parseVersion(const char *text) {
  Version v{0, 0, 0, false};
  if (*text == 'v' || *text == 'V') {
    ++text;
  }
  char tail = 0;
  const int n = sscanf(text, "%d.%d.%d%c", &v.major, &v.minor, &v.patch, &tail);
  v.valid = n == 3 || (n == 2 && sscanf(text, "%d.%d%c", &v.major, &v.minor, &tail) == 2);
  return v;
}

bool versionNewer(const char *candidate, const char *installed) {
  const Version a = parseVersion(candidate), b = parseVersion(installed);
  if (!a.valid || !b.valid) {
    return false;
  }
  if (a.major != b.major) return a.major > b.major;
  if (a.minor != b.minor) return a.minor > b.minor;
  return a.patch > b.patch;
}

void loadOtaInterval() {
  uint16_t hours = 0;
  if (storeReady && nvs_get_u16(store, "ota_h", &hours) == ESP_OK && inRange(hours, OTA_INTERVAL_RANGE_H)) {
    otaIntervalH = hours;
  }
}

bool saveOtaInterval(uint16_t hours) {
  esp_err_t result = nvs_set_u16(store, "ota_h", hours);
  if (result == ESP_OK) {
    result = nvs_commit(store);
  }
  if (result != ESP_OK) {
    return false;
  }
  otaIntervalH = hours;
  return true;
}

bool releaseBuild() {
  return parseVersion(FIRMWARE_VERSION).valid;
}

bool online() {
  return hotspotEnabled() && wifiReady && WiFi.status() == WL_CONNECTED;
}

void setupGithubClient(WiFiClientSecure &client) {
  client.setCACert(GITHUB_ROOTS);
  client.setHandshakeTimeout(15);
  client.setTimeout(15);
}

// Reads the latest release tag from the redirect of github.com/<repo>/releases/latest.
bool fetchLatestTag(char *tag, size_t capacity, String &error) {
  WiFiClientSecure client;
  setupGithubClient(client);
  HTTPClient http;
  if (!http.begin(client, String("https://github.com/") + GITHUB_REPO + "/releases/latest")) {
    error = "Cannot reach GitHub.";
    return false;
  }
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  http.setUserAgent("CarBatteryMonitor/" FIRMWARE_VERSION);
  const char *headers[] = {"Location"};
  http.collectHeaders(headers, 1);
  const int code = http.GET();
  const String location = http.header("Location");
  http.end();
  if (code < 0) {
    error = String("Cannot reach GitHub: ") + HTTPClient::errorToString(code);
    return false;
  }
  const int at = location.indexOf("/releases/tag/");
  if ((code == 301 || code == 302) && at >= 0) {
    copyText(tag, capacity, location.substring(at + 14).c_str());
    return true;
  }
  if (code == 404 || (code == 302 && location.endsWith("/releases"))) {
    error = "No release is published yet.";
  } else {
    error = String("Unexpected answer from GitHub (HTTP ") + code + ").";
  }
  return false;
}

// Saves what lives in RTC memory, which a restart into new firmware does not keep.
void saveStateForRestart() {
  saveHealth();
  saveTrips();
  if (clockReady()) {
    saveClock();
  }
}

bool installRelease(const char *tag, String &error) {
  if (mqtt.connected()) {
    mqtt.publish(statusTopic, "offline", true);
    mqtt.disconnect();  // frees its TLS memory for the download
  }
  saveStateForRestart();
  WiFiClientSecure client;
  setupGithubClient(client);
  httpUpdate.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
  httpUpdate.rebootOnUpdate(false);
  const String url = String("https://github.com/") + GITHUB_REPO + "/releases/download/" + tag + "/firmware.bin";
  Serial.printf("Installing firmware %s from %s\n", tag, url.c_str());
  const t_httpUpdate_return result = httpUpdate.update(client, url);
  if (result == HTTP_UPDATE_OK) {
    return true;
  }
  error = httpUpdate.getLastErrorString();
  if (httpUpdate.getLastError() == HTTP_UE_SERVER_FILE_NOT_FOUND) {
    error = String("Release ") + tag + " has no firmware.bin.";
  }
  return false;
}

void restartSoon(uint32_t delayMs) {
  restartAtMs = millis() + delayMs;
  if (restartAtMs == 0) {
    restartAtMs = 1;
  }
}

void serviceRestart() {
  if (restartAtMs == 0 || static_cast<int32_t>(millis() - restartAtMs) < 0) {
    return;
  }
  saveStateForRestart();
  Serial.println("Restarting.");
  Serial.flush();
  ESP.restart();
}

void serviceOta() {
  if (restartAtMs != 0) {
    return;
  }
  const time_t now = time(nullptr);
  const uint32_t nowMs = millis();
  const bool automatic = net.autoUpdate && releaseBuild() && clockReady() && !liveActive() &&
                         (otaLastCheck == 0 || now - otaLastCheck >= otaIntervalH * 3600L || now < otaLastCheck) &&
                         (!otaFailed || nowMs - otaFailedMs >= OTA_RETRY_MS);
  const bool requested = otaCheckRequested || otaInstallRequested;
  if (!requested && !(automatic && online())) {
    return;
  }
  const bool install = otaInstallRequested;
  otaCheckRequested = otaInstallRequested = false;
  if (!online()) {
    otaStatus = "failed";
    otaMessage = "Needs the phone hotspot for internet.";
    return;
  }
  otaStatus = "checking";
  String error;
  char tag[32];
  if (!fetchLatestTag(tag, sizeof(tag), error)) {
    otaStatus = "failed";
    otaMessage = error;
    otaFailed = true;
    otaFailedMs = nowMs;
    Serial.printf("Update check failed: %s\n", error.c_str());
    return;
  }
  otaFailed = false;
  otaLastCheck = now;
  otaCheckedEpoch = now;
  copyText(otaLatest, sizeof(otaLatest), tag);
  const bool newer = versionNewer(tag, FIRMWARE_VERSION);
  // From a dev build, a requested install accepts any release.
  const bool installable = newer || (install && !releaseBuild() && strcmp(tag, FIRMWARE_VERSION) != 0);
  otaStatus = installable ? "available" : "up_to_date";
  otaMessage = "";
  Serial.printf("Latest release %s, installed %s.\n", tag, FIRMWARE_VERSION);
  // Automatic installs wait until the car is parked, so a drive is logged in one piece.
  if (!installable || !(install || (automatic && !trips.open))) {
    return;
  }
  otaStatus = "installing";
  if (installRelease(tag, error)) {
    Serial.printf("Firmware %s installed.\n", tag);
    restartSoon(500);
  } else {
    otaStatus = "failed";
    otaMessage = error;
    otaFailed = true;
    otaFailedMs = millis();
    Serial.printf("Update failed: %s\n", error.c_str());
  }
}

// ---- deep sleep and the monitoring cycle ----
void enterDeepSleep() {
  if (!saveClock()) {
    loggingFailed = true;
    Serial.println("Logging stopped; clock checkpoint failed before sleep.");
    return;
  }
  saveHealth();
  saveTrips();
  const esp_err_t result = esp_sleep_enable_timer_wakeup(config.sleepSeconds * 1000000ULL);
  if (result != ESP_OK) {
    Serial.printf("ERROR: Cannot enable sleep timer (%d).\n", result);
    loggingFailed = true;
    return;
  }
  setStatusLed(false);
  const esp_err_t holdResult = gpio_hold_en(static_cast<gpio_num_t>(STATUS_LED_PIN));
  if (holdResult != ESP_OK) {
    setStatusLed(true);
    Serial.printf("ERROR: Cannot hold LED off during sleep (%d).\n", holdResult);
    loggingFailed = true;
    return;
  }
  gpio_deep_sleep_hold_en();
  if (wifiReady) {
    stopMqtt();
    MDNS.end();
    webServer.stop();
    const bool apStopped = WiFi.softAPdisconnect(true);
    const bool radioStopped = WiFi.mode(WIFI_OFF);
    if (!apStopped || !radioStopped) {
      Serial.println("ERROR: Wi-Fi shutdown failed; deep sleep will power down the radio.");
    }
    wifiReady = false;
  }
  Serial.printf("Sleeping for %u seconds.\n", config.sleepSeconds);
  Serial.flush();
  LittleFS.end();
  nvs_close(store);
  esp_deep_sleep_start();
}

void serviceMonitoring() {
  if (loggingFailed) {
    return;
  }
  const uint32_t now = millis();
  if (simulatedSleepActive) {
    if (now - simulatedSleepStartedMs < sleepMs() && !liveActive()) {
      return;
    }
    simulatedSleepActive = false;
    Serial.println(liveActive() ? "Live view opened; idle ended." : "Simulated sleep finished.");
  }
  const bool readyToStart = !cycleActive && voltagePresent &&
                            filesystemReady && clockReady();
  const bool cycleComplete = cycleActive && now - cycleStartedMs >= awakeMs();
  if (voltageChecked && now - lastMeasurementMs < measureMs() &&
      !readyToStart && !cycleComplete) {
    return;
  }
  lastMeasurementMs = now;
  float voltage = 0.0f;
  if (!readBatteryVoltage(voltage)) {
    cycleActive = false;
    loggingFailed = true;
    Serial.println("Logging stopped; staying awake for recovery.");
    return;
  }
  readTemperature();
  const bool wasMissing = voltageChecked && !voltagePresent;
  lastVoltage = voltage;
  lastVoltageMs = now;
  voltageChecked = true;
  voltagePresent = voltage > MIN_MONITORING_VOLTAGE;
  if (clockReady() && !saveClock()) {
    cycleActive = false;
    loggingFailed = true;
    Serial.println("Logging stopped; clock checkpoint failed after voltage measurement.");
    return;
  }
  if (!voltagePresent) {
    cycleActive = false;
    if (!wasMissing) {
      Serial.println("No voltage (>1V) detected; staying awake and rechecking.");
    }
    return;
  }
  if (wasMissing) {
    Serial.println("Voltage detected again.");
  }
  if (!filesystemReady || !clockReady()) {
    cycleActive = false;
    return;
  }
  if (!cycleActive) {
    cycleActive = true;
    cycleStartedMs = now;
    Serial.printf("Awake for %u seconds; measuring every %u seconds.\n", config.awakeSeconds,
                  config.measureSeconds);
  } else if (cycleComplete && liveActive()) {
    cycleStartedMs = now;
    Serial.println("Live view open; postponing sleep.");
  } else if (cycleComplete && holdAwakeForDrive(time(nullptr))) {
    cycleStartedMs = now;
    Serial.println("Engine running; staying awake through the drive.");
  } else if (cycleComplete) {
    cycleActive = false;
    if (deepSleepEnabled) {
      enterDeepSleep();
      return;
    }
    saveHealth();
    saveTrips();
    simulatedSleepActive = true;
    simulatedSleepStartedMs = now;
    Serial.printf("Deep sleep off; staying awake for %u seconds.\n", config.sleepSeconds);
    return;
  }
  updateHealth(voltage);
  mqttStatePending = true;
  if (!appendMeasurement(voltage)) {
    loggingFailed = true;
    Serial.println("Logging stopped; staying awake for recovery.");
  }
}

// Erases the log storage (LittleFS). The clock and settings live in NVS and are kept.
bool formatFilesystem() {
  cycleActive = false;
  LittleFS.end();
  filesystemReady = false;
  if (!LittleFS.format() || !LittleFS.begin(false)) {
    Serial.println("ERROR: Filesystem format/mount failed.");
    return false;
  }
  filesystemReady = true;
  loggingFailed = false;
  resetDay(health.dayKey);
  clearTripHistory();
  Serial.println("Filesystem initialized. ALL previous logs erased.");
  return true;
}

void dumpCsv(const char *path = CSV_PATH) {
  if (!filesystemReady) {
    Serial.println("ERROR: Filesystem not mounted.");
    return;
  }
  File file = LittleFS.open(path, FILE_READ);
  if (!file) {
    Serial.println("ERROR: CSV does not exist or cannot be opened.");
    return;
  }
  Serial.println("BEGIN CSV");
  uint8_t buffer[256];
  bool ok = true;
  while (file.available()) {
    const size_t count = file.read(buffer, sizeof(buffer));
    if (count == 0 || Serial.write(buffer, count) != count) {
      Serial.println("\nERROR: CSV transfer failed.");
      ok = false;
      break;
    }
    yield();
  }
  file.close();
  if (ok) {
    Serial.println("END CSV");
  }
}

// ---- web ----
uint32_t secondsRemaining(uint32_t started, uint32_t duration) {
  const uint32_t elapsed = millis() - started;
  return elapsed >= duration ? 0 : (duration - elapsed + 999) / 1000;
}

void sendWebError(int code, const char *message) {
  Serial.print("HTTP ERROR: ");
  Serial.println(message);
  webServer.sendHeader("Cache-Control", "no-store");
  webServer.send(code, "text/plain; charset=utf-8", message);
}

void sendJson(const String &body) {
  webServer.sendHeader("Cache-Control", "no-store");
  webServer.send(200, "application/json", body);
}

String jsonString(const char *text) {
  String out = "\"";
  for (const char *p = text; *p; ++p) {
    if (*p == '"' || *p == '\\') {
      out += '\\';
    }
    if (static_cast<uint8_t>(*p) >= 0x20) {
      out += *p;
    }
  }
  return out + '"';
}

void handleWebStatus() {
  const bool validClock = clockReady();
  char localTime[40] = {};
  if (validClock && !formatLocal(time(nullptr), "%Y-%m-%d %H:%M:%S %Z", localTime, sizeof(localTime))) {
    sendWebError(500, "Cannot format local clock.");
    return;
  }
  const char *state = loggingFailed ? "error" :
                      !voltageChecked ? "checking" :
                      !voltagePresent ? "waiting_voltage" :
                      !filesystemReady ? "waiting_filesystem" :
                      !validClock ? "waiting_clock" : "monitoring";
  String body;
  body.reserve(768);
  body = "{\"state\":\"";
  body += state;
  body += "\",\"car_name\":";
  body += jsonString(carName);
  body += ",\"car_slug\":";
  body += jsonString(carSlug);
  body += ",\"ap_name\":";
  body += jsonString(apName);
  body += ",\"timezone\":\"";
  body += TIMEZONE_NAME;
  body += "\",\"local_time\":";
  if (validClock) {
    body += '"';
    body += localTime;
    body += '"';
  } else {
    body += "null";
  }
  body += ",\"voltage_v\":";
  body += voltageChecked ? String(lastVoltage, 3) : String("null");
  body += ",\"measurement_age_s\":";
  body += voltageChecked ? String((millis() - lastVoltageMs) / 1000) : String("null");
  body += ",\"filesystem_ready\":";
  body += filesystemReady ? "true" : "false";
  body += ",\"logging_failed\":";
  body += loggingFailed ? "true" : "false";
  body += ",\"uptime_s\":";
  body += String(millis() / 1000);
  body += ",\"sleep_in_s\":";
  body += cycleActive && !loggingFailed
            ? String(secondsRemaining(cycleStartedMs, awakeMs())) : String("null");
  body += ",\"next_check_in_s\":";
  if (simulatedSleepActive) {
    body += String(secondsRemaining(simulatedSleepStartedMs, sleepMs()));
  } else {
    body += String(voltageChecked ? secondsRemaining(lastMeasurementMs, measureMs()) : 0);
  }
  body += ",\"sleep_s\":";
  body += String(config.sleepSeconds);
  body += ",\"deep_sleep_enabled\":";
  body += deepSleepEnabled ? "true" : "false";
  body += ",\"live_active\":";
  body += liveActive() ? "true" : "false";
  appendAlertsJson(body);
  size_t storageTotal = 0;
  size_t storageUsed = 0;
  const bool storageKnown = filesystemReady &&
                            esp_littlefs_info("spiffs", &storageTotal, &storageUsed) == ESP_OK;
  body += ",\"storage_total_bytes\":";
  body += storageKnown ? String(storageTotal) : String("null");
  body += ",\"storage_used_bytes\":";
  body += storageKnown ? String(storageUsed) : String("null");
  body += ',';
  appendBatteryJson(body);
  body += '}';
  sendJson(body);
}


String secondsAgo(uint32_t sinceMs, bool valid) {
  return valid ? String((millis() - sinceMs) / 1000) : String("null");
}

// Board access point, phone hotspot and MQTT, for the Settings tab.
void handleWebNetwork() {
  const uint32_t now = millis();
  String body = "{\"ap\":{\"name\":";
  body += jsonString(apName);
  body += ",\"address\":\"192.168.4.1\",\"clients\":";
  body += String(WiFi.softAPgetStationNum());
  body += "},\"hotspot\":{\"configured\":";
  body += hotspotEnabled() ? "true" : "false";
  body += ",\"name\":";
  body += jsonString(net.hotspotSsid);
  const bool connected = hotspotEnabled() && WiFi.status() == WL_CONNECTED;
  const char *hotspotState = !hotspotEnabled() ? "off" : connected ? "connected" :
                             hotspotTrying ? "joining" :
                             hotspotFailure == WL_NO_SSID_AVAIL ? "not_found" :
                             hotspotFailure == WL_CONNECT_FAILED ? "rejected" :
                             hotspotFailure == WL_CONNECTION_LOST ? "lost" : "waiting";
  body += ",\"state\":\"";
  body += hotspotState;
  body += "\",\"address\":";
  body += connected ? jsonString(WiFi.localIP().toString().c_str()) : String("null");
  body += ",\"local_name\":\"";
  body += hostName;
  body += ".local\",\"rssi\":";
  body += connected ? String(WiFi.RSSI()) : String("null");
  body += ",\"connected_s\":";
  body += secondsAgo(hotspotConnectedMs, connected);
  body += ",\"retry_s\":";
  body += hotspotEnabled() && !connected && !hotspotTrying
              ? String(static_cast<long>(HOTSPOT_RETRY_MS - std::min(HOTSPOT_RETRY_MS, now - hotspotAttemptMs)) / 1000)
              : String("null");
  body += ",\"clock_synced_s\":";
  body += ntpLastSync ? String(static_cast<long>(time(nullptr) - ntpLastSync)) : String("null");
  body += "},\"mqtt\":{\"configured\":";
  body += mqttEnabled() ? "true" : "false";
  body += ",\"host\":";
  body += jsonString(net.mqttHost);
  body += ",\"port\":";
  body += String(net.mqttPort);
  body += ",\"tls\":";
  body += net.mqttTls ? "true" : "false";
  body += ",\"connected\":";
  body += mqttEnabled() && mqtt.connected() ? "true" : "false";
  body += ",\"error\":";
  body += String(mqtt.state());
  body += ",\"tried\":";
  body += mqttFirstAttempt ? "false" : "true";
  body += ",\"connected_s\":";
  body += secondsAgo(mqttConnectedMs, mqttEnabled() && mqtt.connected());
  body += ",\"published_s\":";
  body += secondsAgo(mqttLastPublishMs, mqttEverPublished);
  body += ",\"topic\":";
  body += jsonString(stateTopic);
  body += "}}";
  sendJson(body);
}

// ---- Settings: firmware and connections ----
void handleWebUpdateGet() {
  const time_t now = time(nullptr);
  String body = "{\"version\":";
  body += jsonString(FIRMWARE_VERSION);
  body += ",\"release_build\":";
  body += releaseBuild() ? "true" : "false";
  body += ",\"repo\":";
  body += jsonString(GITHUB_REPO);
  body += ",\"auto\":";
  body += net.autoUpdate ? "true" : "false";
  body += ",\"interval_h\":";
  body += String(otaIntervalH);
  body += ",\"interval_min_h\":";
  body += String(OTA_INTERVAL_RANGE_H.min);
  body += ",\"interval_max_h\":";
  body += String(OTA_INTERVAL_RANGE_H.max);
  body += ",\"next_check_s\":";
  body += net.autoUpdate && releaseBuild() && otaLastCheck && now >= otaLastCheck
              ? String(std::max(0L, static_cast<long>(otaLastCheck + otaIntervalH * 3600L - now)))
              : String("null");
  body += ",\"online\":";
  body += online() ? "true" : "false";
  body += ",\"latest\":";
  body += otaLatest[0] ? jsonString(otaLatest) : String("null");
  body += ",\"newer\":";
  body += otaLatest[0] && versionNewer(otaLatest, FIRMWARE_VERSION) ? "true" : "false";
  body += ",\"checked_s\":";
  body += otaCheckedEpoch ? String(static_cast<long>(now - otaCheckedEpoch)) : String("null");
  body += ",\"status\":\"";
  body += restartAtMs ? "restarting" : otaCheckRequested || otaInstallRequested ? "checking" : otaStatus;
  body += "\",\"message\":";
  body += jsonString(otaMessage.c_str());
  body += '}';
  sendJson(body);
}

// action=check | install | auto (value=1 or 0) | interval (value=hours)
void handleWebUpdatePost() {
  const String action = webServer.arg("action");
  if (action == "check") {
    otaCheckRequested = true;
  } else if (action == "install") {
    otaInstallRequested = true;
  } else if (action == "interval") {
    const long hours = webServer.arg("value").toInt();
    if (!inRange(hours, OTA_INTERVAL_RANGE_H)) {
      sendWebError(400, "Check every 1 to 168 hours.");
      return;
    }
    if (!saveOtaInterval(static_cast<uint16_t>(hours))) {
      sendWebError(500, "Cannot save the setting.");
      return;
    }
  } else if (action == "auto") {
    net.autoUpdate = webServer.arg("value") == "1";
    if (!saveNetConfig()) {
      sendWebError(500, "Cannot save the setting.");
      return;
    }
  } else {
    sendWebError(400, "Unknown action.");
    return;
  }
  if ((action == "check" || action == "install") && !online()) {
    otaCheckRequested = otaInstallRequested = false;
    sendWebError(409, "Needs the phone hotspot for internet. Or upload firmware.bin from a file.");
    return;
  }
  handleWebUpdateGet();
}

// Firmware upload from the browser: the body is written straight into the spare app slot.
String uploadError;

void handleFirmwareUpload() {
  HTTPUpload &upload = webServer.upload();
  if (upload.status == UPLOAD_FILE_START) {
    uploadError = "";
    Serial.printf("Firmware upload: %s\n", upload.filename.c_str());
    if (mqtt.connected()) {
      mqtt.disconnect();
    }
    if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
      uploadError = Update.errorString();
    }
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (uploadError.isEmpty() && Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
      uploadError = Update.errorString();
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    if (uploadError.isEmpty() && !Update.end(true)) {
      uploadError = Update.errorString();
    }
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    Update.abort();
    uploadError = "The upload was interrupted.";
  }
}

void handleFirmwareUploadDone() {
  if (!uploadError.isEmpty() || !Update.isFinished()) {
    if (Update.isRunning()) {
      Update.abort();
    }
    const String message = String("Not installed: ") +
                           (uploadError.isEmpty() ? "no file received." : uploadError.c_str()) +
                           " Use firmware.bin from a release.";
    sendWebError(400, message.c_str());
    return;
  }
  webServer.sendHeader("Cache-Control", "no-store");
  webServer.send(200, "text/plain", "Installed. The board restarts now; reconnect to its Wi-Fi in about 20 s.");
  restartSoon(1000);
}

void handleWebConnectionsGet() {
  String body = "{\"car_name\":";
  body += jsonString(carName);
  body += ",\"ap_name\":";
  body += jsonString(apName);
  body += ",\"ap_password_default\":";
  body += strcmp(net.apPassword, DEFAULT_AP_PASSWORD) == 0 ? "true" : "false";
  body += ",\"hotspot_ssid\":";
  body += jsonString(net.hotspotSsid);
  body += ",\"hotspot_password_set\":";
  body += net.hotspotPassword[0] ? "true" : "false";
  body += ",\"mqtt_host\":";
  body += jsonString(net.mqttHost);
  body += ",\"mqtt_port\":";
  body += String(net.mqttPort);
  body += ",\"mqtt_tls\":";
  body += net.mqttTls ? "true" : "false";
  body += ",\"mqtt_user\":";
  body += jsonString(net.mqttUser);
  body += ",\"mqtt_password_set\":";
  body += net.mqttPassword[0] ? "true" : "false";
  body += '}';
  sendJson(body);
}

// Empty password fields keep the stored password; clear_* fields remove one.
void handleWebConnectionsPost() {
  NetConfig next = net;
  auto text = [&](const char *name, char *target, size_t capacity) -> bool {
    if (!webServer.hasArg(name)) {
      return true;
    }
    const String value = webServer.arg(name);
    if (value.length() >= capacity) {
      return false;
    }
    copyText(target, capacity, value.c_str());
    return true;
  };
  const String ap = webServer.arg("ap_password");
  if (!ap.isEmpty()) {
    if (!validApPassword(ap.c_str())) {
      sendWebError(400, "The board Wi-Fi password needs 8 to 63 characters.");
      return;
    }
    copyText(next.apPassword, sizeof(next.apPassword), ap.c_str());
  }
  bool ok = text("hotspot_ssid", next.hotspotSsid, sizeof(next.hotspotSsid)) &&
            text("mqtt_host", next.mqttHost, sizeof(next.mqttHost)) &&
            text("mqtt_user", next.mqttUser, sizeof(next.mqttUser));
  if (!webServer.arg("hotspot_password").isEmpty()) {
    ok = ok && text("hotspot_password", next.hotspotPassword, sizeof(next.hotspotPassword));
  } else if (webServer.arg("clear_hotspot_password") == "1") {
    next.hotspotPassword[0] = '\0';
  }
  if (!webServer.arg("mqtt_password").isEmpty()) {
    ok = ok && text("mqtt_password", next.mqttPassword, sizeof(next.mqttPassword));
  } else if (webServer.arg("clear_mqtt_password") == "1") {
    next.mqttPassword[0] = '\0';
  }
  if (!ok) {
    sendWebError(400, "A value is too long.");
    return;
  }
  if (next.hotspotPassword[0] && strlen(next.hotspotPassword) < 8) {
    sendWebError(400, "A hotspot password has at least 8 characters.");
    return;
  }
  if (webServer.hasArg("mqtt_port")) {
    const long port = webServer.arg("mqtt_port").toInt();
    if (port < 1 || port > 65535) {
      sendWebError(400, "The MQTT port must be 1 to 65535.");
      return;
    }
    next.mqttPort = static_cast<uint16_t>(port);
  }
  if (webServer.hasArg("mqtt_tls")) {
    next.mqttTls = webServer.arg("mqtt_tls") == "1";
  }
  const bool carGiven = webServer.hasArg("car_name");
  String car = webServer.arg("car_name");
  car.trim();
  if (carGiven && !validCarName(car.c_str())) {
    sendWebError(400, "The car name can have up to 24 characters, without quotes or backslashes.");
    return;
  }
  const NetConfig previous = net;
  net = next;
  if (!saveNetConfig()) {
    net = previous;
    sendWebError(500, "Cannot save the settings.");
    return;
  }
  if (carGiven && car != carName && !saveCarName(car.c_str())) {
    sendWebError(500, "Cannot save the car name.");
    return;
  }
  webServer.sendHeader("Cache-Control", "no-store");
  webServer.send(200, "text/plain", "Saved. The board restarts to apply them; reconnect to its Wi-Fi in about 20 s.");
  restartSoon(1500);
}

void handleWebHealth() {
  const time_t now = time(nullptr);
  const float drain = drainRate();
  String body;
  body.reserve(2048);
  body = "{";
  appendBatteryJson(body);
  // charging system: now, or from the last drive
  const bool chargingNow = voltageChecked && isCharging(lastVoltage);
  const float chargeV = chargingNow ? lastVoltage : health.chargeVoltage;
  const float peakV = health.chargeVoltage;
  const char *verdict = chargeVerdict();
  body += ",\"charging\":{\"now\":";
  body += chargingNow ? "true" : "false";
  body += ",\"voltage_v\":";
  body += jsonNumber(chargeV, 2);
  body += ",\"peak_v\":";
  body += jsonNumber(peakV, 2);
  body += ",\"verdict\":";
  body += verdict ? String("\"") + verdict + "\"" : String("null");
  float lowV, highV;
  chargeLimits(lowV, highV);
  body += ",\"low_v\":";
  body += String(lowV, 2);
  body += ",\"high_v\":";
  body += String(highV, 2);
  body += ",\"since_s\":";
  body += health.lastChargeEpoch && clockReady() ? String(static_cast<long>(now - health.lastChargeEpoch))
                                                 : String("null");
  body += ",\"ripple_v\":";
  body += jsonNumber(health.rippleMv / 1000.0f, 2);
  body += ",\"noise_v\":";
  body += jsonNumber(health.noiseMv / 1000.0f, 2);
  body += "},\"drain\":{\"v_per_day\":";
  body += jsonNumber(drain, 3);
  body += ",\"hours\":";
  body += String(health.drainLastT, 1);
  body += ",\"points\":";
  body += String(health.drainPoints);
  body += ",\"collecting\":";
  body += isRested(now) ? "true" : "false";
  body += ",\"previous_v_per_day\":";
  body += jsonNumber(health.previousDrain, 3);
  float days = NAN;
  const float warn = config.lowWarnMv / 1000.0f;
  if (!std::isnan(drain) && drain > 0.002f && voltageChecked && lastVoltage > warn && !batteryProfile().flat) {
    days = (lastVoltage - warn) / drain;
  }
  body += ",\"days_to_warning\":";
  body += jsonNumber(days, 1);
  body += ",\"ma\":";
  body += jsonNumber(drainMilliamps(drain), 0);
  const bool elevated = drainElevated(drain);
  body += ",\"elevated\":";
  body += elevated ? "true" : "false";
  body += "},\"today\":{\"min_v\":";
  body += jsonNumber(health.dayMin, 3);
  body += ",\"max_v\":";
  body += jsonNumber(health.dayMax, 3);
  body += ",\"avg_v\":";
  body += health.dayCount ? String(health.daySum / health.dayCount, 3) : String("null");
  body += ",\"rested_min_v\":";
  body += jsonNumber(health.dayRestMin, 3);
  body += ",\"readings\":";
  body += String(health.dayCount);
  body += ",\"starts\":";
  body += String(health.dayStarts);
  body += '}';
  appendTripsJson(body, now);
  appendCrankJson(body);
  appendSohJson(body);
  body += ",\"crank_v\":";
  body += String(config.crankMv / 1000.0f, 2);
  body += '}';
  sendJson(body);
}

// Header plus the last maxRows rows of a CSV file.
bool readCsvTail(const char *vfsPath, const char *header, unsigned maxRows, String &csv,
                 const char *&error) {
  FILE *file = fopen(vfsPath, "r");
  if (file == nullptr) {
    if (errno == ENOENT) {
      csv = header;
      return true;
    }
    error = "Cannot open CSV for reading.";
    return false;
  }
  static char tail[6145];
  if (fseek(file, 0, SEEK_END) != 0) {
    fclose(file);
    error = "Cannot seek CSV.";
    return false;
  }
  const long size = ftell(file);
  const long offset = size > static_cast<long>(sizeof(tail) - 1) ? size - static_cast<long>(sizeof(tail) - 1) : 0;
  if (size < 0 || fseek(file, offset, SEEK_SET) != 0) {
    fclose(file);
    error = "Cannot seek CSV tail.";
    return false;
  }
  const size_t count = fread(tail, 1, sizeof(tail) - 1, file);
  bool ok = ferror(file) == 0;
  if (fclose(file) != 0) {
    ok = false;
  }
  if (!ok) {
    error = "Cannot read CSV tail.";
    return false;
  }
  tail[count] = '\0';
  if (count > 0 && tail[count - 1] != '\n') {
    error = "CSV has an incomplete final row. Download and recover it before erasing.";
    return false;
  }
  char *first = tail;
  if (offset > 0) {
    char *newline = strchr(first, '\n');
    if (newline == nullptr) {
      error = "CSV row exceeds the tail limit.";
      return false;
    }
    first = newline + 1;
  } else if (strncmp(first, header, strlen(header)) == 0) {
    first += strlen(header);
  }
  unsigned separators = 0;
  for (char *p = tail + count; p > first;) {
    --p;
    if (*p == '\n' && p != tail + count - 1 && ++separators == maxRows) {
      first = p + 1;
      break;
    }
  }
  csv = header;
  csv += first;
  return true;
}

void sendCsvTail(const char *vfsPath, const char *header, unsigned maxRows) {
  if (!filesystemReady) {
    sendWebError(503, "Filesystem not mounted. Format the flash in Settings.");
    return;
  }
  String csv;
  const char *error = nullptr;
  if (!readCsvTail(vfsPath, header, maxRows, csv, error)) {
    sendWebError(500, error);
    return;
  }
  webServer.sendHeader("Cache-Control", "no-store");
  webServer.send(200, "text/csv; charset=utf-8", csv);
}

void handleWebClock() {
  if (!webServer.hasArg("epoch")) {
    sendWebError(400, "Missing epoch (UTC Unix seconds).");
    return;
  }
  const String value = webServer.arg("epoch");
  if (value.length() > 20) {
    sendWebError(400, "Timestamp is too long.");
    return;
  }
  const char *error = nullptr;
  const ClockSetResult result = setClockFromText(value.c_str(), error);
  if (result != ClockSetResult::Ok) {
    sendWebError(result == ClockSetResult::Invalid ? 400 : 500, error);
    return;
  }
  Serial.println("UTC clock set and saved from Wi-Fi.");
  webServer.sendHeader("Cache-Control", "no-store");
  webServer.send(200, "text/plain", "Clock set and saved (Europe/Tallinn display).");
}

// GET /api/live?since=<seq>: 5 ms steps written since <seq>, as flat
// [min,max,avg,...] battery millivolts. "c" lists offsets of over-range steps.
void handleWebLive() {
  liveLastRequestMs = millis();
  liveRequested = true;
  const uint32_t seq = liveSeq.load(std::memory_order_acquire);
  uint32_t from = seq;
  if (webServer.hasArg("since")) {
    const uint32_t since = strtoul(webServer.arg("since").c_str(), nullptr, 10);
    if (since <= seq) {  // a larger value means the board restarted
      from = since;
    }
  }
  if (seq - from > LIVE_MAX_BUCKETS_PER_RESPONSE) {
    from = seq - LIVE_MAX_BUCKETS_PER_RESPONSE;  // client fell behind; it shows a gap
  }
  // The ring holds far more than one response, so the sampler cannot overwrite
  // these entries while they are being copied.
  String body;
  body.reserve(96 + (seq - from) * 19);
  body = "{\"from\":";
  body += String(from);
  body += ",\"seq\":";
  body += String(seq);
  body += ",\"step_us\":";
  body += String(LIVE_BUCKET_US);
  body += ",\"rate\":";
  body += String(liveSampleRate.load());
  body += ",\"b\":[";
  String clipped;
  for (uint32_t i = from; i < seq; ++i) {
    const LiveBucket bucket = liveBuckets[i % LIVE_BUCKET_COUNT];
    if (i != from) {
      body += ',';
    }
    body += String(bucket.minMv);
    body += ',';
    body += String(bucket.maxMv);
    body += ',';
    body += String(bucket.avgMv);
    if (bucket.clipped) {
      if (clipped.length() > 0) {
        clipped += ',';
      }
      clipped += String(i - from);
    }
  }
  body += "],\"c\":[";
  body += clipped;
  body += "]}";
  sendJson(body);
}

void appendSettingsJson(String &body) {
  body = "{\"sleep_s\":";
  body += String(config.sleepSeconds);
  body += ",\"awake_s\":";
  body += String(config.awakeSeconds);
  body += ",\"measure_s\":";
  body += String(config.measureSeconds);
  body += ",\"low_warn_v\":";
  body += String(config.lowWarnMv / 1000.0f, 2);
  body += ",\"crank_v\":";
  body += String(config.crankMv / 1000.0f, 2);
  body += ",\"calibration\":";
  body += String(config.calibrationPpm / 1000000.0f, 4);
  body += ",\"temp_offset_c\":";
  body += String(tempOffsetDeci / 10.0f, 1);
  body += ",\"temp_sensor\":";
  body += bmeAddress ? "true" : "false";
  body += ",\"deep_sleep_enabled\":";
  body += deepSleepEnabled ? "true" : "false";
  body += ",\"battery_type\":\"";
  body += batteryProfile().key;
  body += "\",\"capacity_ah\":";
  body += String(batteryAh);
  body += ",\"weak_crank_v\":";
  body += String(weakCrankMv / 1000.0f, 1);
  body += ",\"battery_fitted\":";
  body += batteryFitted ? "\"" + formatDate(batteryFitted) + "\"" : String("null");
  body += '}';
}

void handleWebSettingsGet() {
  String body;
  appendSettingsJson(body);
  sendJson(body);
}

bool argNumber(const char *name, float &value) {
  if (!webServer.hasArg(name)) {
    return false;
  }
  const String text = webServer.arg(name);
  char *end = nullptr;
  value = strtof(text.c_str(), &end);
  return end != text.c_str() && *end == '\0' && std::isfinite(value);
}

void handleWebSettingsPost() {
  Config next = config;
  bool ok = true;
  // Reads an optional field scaled to a whole number; out-of-range input fails validation.
  auto field = [&](const char *name, float scale, uint16_t &target) {
    float value = 0;
    if (!webServer.hasArg(name)) {
      return;
    }
    if (!argNumber(name, value) || value * scale < 0 || value * scale > 65535) {
      ok = false;
      return;
    }
    target = static_cast<uint16_t>(lroundf(value * scale));
  };
  field("sleep_s", 1, next.sleepSeconds);
  field("awake_s", 1, next.awakeSeconds);
  field("measure_s", 1, next.measureSeconds);
  field("low_warn_v", 1000, next.lowWarnMv);
  field("crank_v", 1000, next.crankMv);
  uint8_t nextType = batteryType;
  if (webServer.hasArg("battery_type")) {
    const String key = webServer.arg("battery_type");
    nextType = BATTERY_PROFILE_COUNT;
    for (uint8_t i = 0; i < BATTERY_PROFILE_COUNT; ++i) {
      if (key == BATTERY_PROFILES[i].key) {
        nextType = i;
      }
    }
    if (nextType == BATTERY_PROFILE_COUNT) {
      sendWebError(400, "Unknown battery type.");
      return;
    }
  }
  // A new battery type brings its own warning and crank levels, unless they were changed by hand.
  const BatteryProfile &from = batteryProfile();
  const BatteryProfile &to = BATTERY_PROFILES[nextType];
  if (!webServer.hasArg("low_warn_v") && next.lowWarnMv == from.warnMv) {
    next.lowWarnMv = to.warnMv;
  }
  if (!webServer.hasArg("crank_v") && next.crankMv == from.crankMv) {
    next.crankMv = to.crankMv;
  }
  uint16_t nextWeak = weakCrankMv;
  field("weak_crank_v", 1000, nextWeak);
  if (!webServer.hasArg("weak_crank_v") && nextWeak == from.weakMv) {
    nextWeak = to.weakMv;
  }
  if (!inRange(nextWeak, WEAK_CRANK_RANGE)) {
    ok = false;
  }
  if (!ok || !configValid(next)) {
    sendWebError(400, "Out of range. Sleep 60-3600 s, awake 20-600 s, readings every 5-60 s and "
                      "shorter than awake, warning 11.0-13.2 V, crank threshold 8.0-12.5 V, "
                      "weak crank alert 6.0-11.5 V.");
    return;
  }
  uint32_t nextFitted = batteryFitted;
  if (webServer.hasArg("battery_fitted")) {
    const String text = webServer.arg("battery_fitted");
    nextFitted = text.length() ? parseDate(text.c_str()) : 0;
    const uint32_t today = todayDate();
    if ((text.length() && nextFitted == 0) || (today && nextFitted > today)) {
      sendWebError(400, "Battery fitted must be a date from 2000 up to today, or empty if unknown.");
      return;
    }
  }
  uint16_t nextAh = batteryAh;
  field("capacity_ah", 1, nextAh);
  if (!ok || !capacityValid(nextAh)) {
    sendWebError(400, "Capacity must be 2-250 Ah, or empty if unknown.");
    return;
  }
  const bool sleepGiven = webServer.hasArg("deep_sleep");
  const bool nextSleep = webServer.arg("deep_sleep") == "1";
  const Config previous = config;
  config = next;
  if (!saveConfig()) {
    config = previous;
    sendWebError(500, "Cannot save settings.");
    return;
  }
  applyConfig();
  if (sleepGiven && nextSleep != deepSleepEnabled) {
    if (!saveDeepSleep(nextSleep)) {
      sendWebError(500, "Cannot save the deep sleep setting.");
      return;
    }
    if (nextSleep) {
      simulatedSleepActive = false;  // end an idle period; sleep after the next cycle
    }
    Serial.printf("Deep sleep %s.\n", nextSleep ? "on" : "off");
  }
  if (nextFitted != batteryFitted) {
    if (!saveFitted(nextFitted)) {
      sendWebError(500, "Cannot save the battery date.");
      return;
    }
    rebuildCrank();  // count only this battery's starts
    trimHistory(false);
    mqttStatePending = true;
  }
  if (nextWeak != weakCrankMv) {
    if (!saveWeakCrank(nextWeak)) {
      sendWebError(500, "Cannot save the weak crank level.");
      return;
    }
    mqttStatePending = true;
  }
  if (nextType != batteryType || nextAh != batteryAh) {
    if (!saveBattery(nextType, nextAh)) {
      sendWebError(500, "Cannot save the battery type.");
      return;
    }
    mqttDiscoveryPending = true;
    mqttStatePending = true;
    Serial.printf("Battery: %s, %u Ah.\n", batteryProfile().label, batteryAh);
  }
  Serial.println("Settings saved from Wi-Fi.");
  handleWebSettingsGet();
}

// POST actual=<multimeter volts> to calibrate, or reset=1 for the default factor.
void handleWebCalibrate() {
  Config next = config;
  if (webServer.hasArg("reset")) {
    next.calibrationPpm = DEFAULT_CONFIG.calibrationPpm;
  } else {
    float actual = 0;
    if (!argNumber("actual", actual) || actual < 5.0f || actual > 20.0f) {
      sendWebError(400, "Enter the multimeter reading in volts (5-20 V).");
      return;
    }
    float measured = 0;
    if (!readBatteryVoltage(measured) || measured < 5.0f) {
      sendWebError(500, "Cannot take a reading to compare with.");
      return;
    }
    const float factor = config.calibrationPpm / 1000000.0f * actual / measured;
    next.calibrationPpm = static_cast<uint32_t>(lroundf(factor * 1000000.0f));
    if (!inRange(next.calibrationPpm, CALIBRATION_RANGE)) {
      sendWebError(400, "That would change readings by more than 20%. Check the multimeter and wiring.");
      return;
    }
    lastVoltage = actual;
  }
  const Config previous = config;
  config = next;
  if (!saveConfig()) {
    config = previous;
    sendWebError(500, "Cannot save the calibration.");
    return;
  }
  applyConfig();
  Serial.printf("Calibration factor now %.4f.\n", config.calibrationPpm / 1000000.0f);
  handleWebSettingsGet();
}

// POST actual=<reference thermometer °C> to correct the temperature sensor, or reset=1 to remove the offset.
void handleWebCalibrateTemp() {
  int16_t next = 0;
  if (!webServer.hasArg("reset")) {
    float actual = 0, raw = NAN;
    if (!argNumber("actual", actual) || actual < -40.0f || actual > 60.0f) {
      sendWebError(400, "Enter the thermometer reading in \u00b0C (-40 to 60).");
      return;
    }
    if (bmeAddress == 0 || !bmeMeasure(raw)) {
      sendWebError(500, "No temperature sensor found to calibrate.");
      return;
    }
    const long deci = lroundf((actual - raw) * 10);
    if (labs(deci) > TEMP_OFFSET_MAX_DECI) {
      sendWebError(400, "That would correct the sensor by more than 15 \u00b0C. Check the thermometer and where the sensor sits.");
      return;
    }
    next = static_cast<int16_t>(deci);
  }
  const float change = (next - tempOffsetDeci) / 10.0f;
  if (!saveTempOffset(next)) {
    sendWebError(500, "Cannot save the temperature calibration.");
    return;
  }
  airTempC += change;  // NAN stays NAN
  batteryTempC += change;
  Serial.printf("Temperature offset now %+.1f \u00b0C.\n", tempOffsetDeci / 10.0f);
  handleWebSettingsGet();
}

void handleWebFormat() {
  if (webServer.arg("confirm") != "FORMAT") {
    sendWebError(400, "Missing confirmation.");
    return;
  }
  if (!formatFilesystem()) {
    sendWebError(500, "Format or mount failed. Check the serial output.");
    return;
  }
  Serial.println("Flash formatted from Wi-Fi.");
  webServer.sendHeader("Cache-Control", "no-store");
  webServer.send(200, "text/plain", "Flash formatted. All logs erased.");
}

void handleWebClearLogs() {
  if (!filesystemReady) {
    sendWebError(503, "Filesystem not mounted.");
    return;
  }
  if (webServer.arg("confirm") != "ERASE") {
    sendWebError(400, "Missing confirmation.");
    return;
  }
  for (const char *path : {CSV_VFS_PATH, OLD_CSV_VFS_PATH, STARTS_VFS_PATH, DAILY_VFS_PATH, TRIPS_VFS_PATH, PARK_VFS_PATH}) {
    if (unlink(path) != 0 && errno != ENOENT) {
      sendWebError(500, "Cannot delete a log file.");
      return;
    }
  }
  resetDay(health.dayKey);
  saveHealth();
  clearTripHistory();
  Serial.println("All logs cleared from Wi-Fi.");
  webServer.sendHeader("Cache-Control", "no-store");
  webServer.send(200, "text/plain", "Logs cleared.");
}

size_t fileSize(const char *vfsPath) {
  struct stat info {};
  return stat(vfsPath, &info) == 0 ? static_cast<size_t>(info.st_size) : 0;
}

bool streamFilePart(const char *path, size_t skip) {
  File file = LittleFS.open(path, FILE_READ);
  if (!file || (skip > 0 && !file.seek(skip))) {
    return false;
  }
  static char buffer[1024];
  while (file.available()) {
    const size_t count = file.read(reinterpret_cast<uint8_t *>(buffer), sizeof(buffer));
    if (count == 0) {
      break;
    }
    webServer.sendContent(buffer, count);
    yield();
  }
  file.close();
  return true;
}

void sendDownloadHeaders(const char *filename, size_t length) {
  webServer.sendHeader("Cache-Control", "no-store");
  String disposition = "attachment; filename=";
  disposition += carSlug;
  disposition += '-';
  disposition += filename;
  webServer.sendHeader("Content-Disposition", disposition);
  webServer.setContentLength(length);
  webServer.send(200, "text/csv", "");
}

// The full voltage log: the rotated file first, then the current one without its header.
void handleWebDownload() {
  if (!filesystemReady) {
    sendWebError(503, "Filesystem not mounted.");
    return;
  }
  const size_t oldSize = fileSize(OLD_CSV_VFS_PATH);
  const size_t newSize = fileSize(CSV_VFS_PATH);
  const size_t header = strlen(CSV_HEADER);
  if (oldSize == 0 && newSize == 0) {
    sendWebError(404, "No log yet.");
    return;
  }
  const size_t skip = oldSize > 0 && newSize > header ? header : 0;
  const size_t newPart = oldSize > 0 && newSize <= header ? 0 : newSize - skip;
  sendDownloadHeaders("voltages.csv", oldSize + newPart);
  if (oldSize > 0) {
    streamFilePart(OLD_CSV_PATH, 0);
  }
  if (newPart > 0) {
    streamFilePart(CSV_PATH, skip);
  }
}

void sendFileDownload(const char *path, const char *vfsPath, const char *filename) {
  if (!filesystemReady) {
    sendWebError(503, "Filesystem not mounted.");
    return;
  }
  const size_t size = fileSize(vfsPath);
  if (size == 0) {
    sendWebError(404, "Nothing recorded yet.");
    return;
  }
  sendDownloadHeaders(filename, size);
  streamFilePart(path, 0);
}

void startWifi() {
  const IPAddress address(192, 168, 4, 1);
  const IPAddress mask(255, 255, 255, 0);
  WiFi.setHostname(hostName);  // how the phone hotspot or router lists it
  if (!WiFi.mode(hotspotEnabled() ? WIFI_AP_STA : WIFI_AP) || !WiFi.softAPConfig(address, address, mask) ||
      !WiFi.softAP(apName, net.apPassword)) {
    Serial.println("ERROR: Cannot start Wi-Fi access point; serial monitoring remains available.");
    if (!WiFi.mode(WIFI_OFF)) {
      Serial.println("ERROR: Cannot turn off Wi-Fi after access point failure.");
    }
    return;
  }
  webServer.on("/", HTTP_GET, []() {
    webServer.sendHeader("Cache-Control", "no-store");
    webServer.sendHeader("Content-Encoding", "gzip");
    webServer.send_P(200, "text/html; charset=utf-8", reinterpret_cast<const char *>(WEB_PAGE_GZ), WEB_PAGE_GZ_LEN);
  });
  webServer.on("/api/status", HTTP_GET, handleWebStatus);
  webServer.on("/api/health", HTTP_GET, handleWebHealth);
  webServer.on("/api/network", HTTP_GET, handleWebNetwork);
  webServer.on("/api/update", HTTP_GET, handleWebUpdateGet);
  webServer.on("/api/update", HTTP_POST, handleWebUpdatePost);
  webServer.on("/api/firmware", HTTP_POST, handleFirmwareUploadDone, handleFirmwareUpload);
  webServer.on("/api/connections", HTTP_GET, handleWebConnectionsGet);
  webServer.on("/api/connections", HTTP_POST, handleWebConnectionsPost);
  webServer.on("/api/logs", HTTP_GET, []() { sendCsvTail(CSV_VFS_PATH, CSV_HEADER, 50); });
  webServer.on("/api/starts", HTTP_GET, []() { sendCsvTail(STARTS_VFS_PATH, STARTS_HEADER, 40); });
  webServer.on("/api/daily", HTTP_GET, []() { sendCsvTail(DAILY_VFS_PATH, DAILY_HEADER, 90); });
  webServer.on("/api/trips", HTTP_GET, []() { sendCsvTail(TRIPS_VFS_PATH, TRIPS_HEADER, 30); });
  webServer.on("/api/park", HTTP_GET, []() { sendCsvTail(PARK_VFS_PATH, PARK_HEADER, 20); });
  webServer.on("/api/live", HTTP_GET, handleWebLive);
  webServer.on("/api/clock", HTTP_POST, handleWebClock);
  webServer.on("/api/settings", HTTP_GET, handleWebSettingsGet);
  webServer.on("/api/settings", HTTP_POST, handleWebSettingsPost);
  webServer.on("/api/calibrate", HTTP_POST, handleWebCalibrate);
  webServer.on("/api/calibrate-temp", HTTP_POST, handleWebCalibrateTemp);
  webServer.on("/api/crank/reset", HTTP_POST, []() {  // a new battery was fitted today
    const uint32_t today = todayDate();
    if (today == 0) {
      sendWebError(409, "Set the clock first, or enter the date under Battery fitted.");
      return;
    }
    resetCrank();
    trimHistory(true);
    if (!saveFitted(today) || !saveCrank()) {
      sendWebError(500, "Cannot save the new battery.");
      return;
    }
    mqttStatePending = true;
    Serial.println("New battery fitted today; crank health reset.");
    webServer.sendHeader("Cache-Control", "no-store");
    webServer.send(200, "text/plain", "Fitted today. The next 20 captured starts become the new battery's reference.");
  });
  webServer.on("/api/logs/clear", HTTP_POST, handleWebClearLogs);
  webServer.on("/api/format", HTTP_POST, handleWebFormat);
  webServer.on("/voltages.csv", HTTP_GET, handleWebDownload);
  webServer.on("/starts.csv", HTTP_GET, []() { sendFileDownload(STARTS_PATH, STARTS_VFS_PATH, "starts.csv"); });
  webServer.on("/daily.csv", HTTP_GET, []() { sendFileDownload(DAILY_PATH, DAILY_VFS_PATH, "daily.csv"); });
  webServer.on("/trips.csv", HTTP_GET, []() { sendFileDownload(TRIPS_PATH, TRIPS_VFS_PATH, "trips.csv"); });
  webServer.on("/park.csv", HTTP_GET, []() { sendFileDownload(PARK_PATH, PARK_VFS_PATH, "park.csv"); });
  webServer.onNotFound([]() { sendWebError(404, "Not found."); });
  webServer.begin();
  wifiReady = true;
  Serial.printf("Password-protected Wi-Fi %s ready: http://192.168.4.1\n", apName);
  // http://battery-<car>.local on the hotspot or home network (mDNS follows the IP once joined).
  if (MDNS.begin(hostName)) {
    MDNS.addService("http", "tcp", 80);
  } else {
    Serial.println("ERROR: Cannot start mDNS; use the IP address instead.");
  }
  setupMqtt();
  startHotspot();
}

void startSampler() {
  crankQueue = xQueueCreate(4, sizeof(CrankEvent));
  if (crankQueue == nullptr ||
      xTaskCreate(samplerTaskMain, "sampler", 4096, nullptr, tskIDLE_PRIORITY, &samplerTask) != pdPASS) {
    samplerTask = nullptr;
    Serial.println("ERROR: Cannot start the fast sampler; Live and crank capture are off.");
  }
}

void handleCommand() {
  if (strncmp(command, "SETTIME ", 8) == 0) {
    const char *error = nullptr;
    if (setClockFromText(command + 8, error) != ClockSetResult::Ok) {
      Serial.print("ERROR: ");
      Serial.println(error);
      return;
    }
    Serial.println("UTC clock set and saved.");
  } else if (strcmp(command, "DUMP") == 0) {
    dumpCsv();
  } else if (strcmp(command, "FORMAT ERASE") == 0) {
    formatFilesystem();
  } else if (strcmp(command, "HELP") == 0) {
    printHelp();
  } else {
    Serial.println("ERROR: Unknown command. Type HELP.");
  }
}
} // namespace

void setup() {
  Serial.begin(115200);
  delay(300);
  // Configure the off level before releasing the previous sleep's pin hold.
  setStatusLed(false);
  pinMode(STATUS_LED_PIN, OUTPUT);
  gpio_deep_sleep_hold_dis();
  const esp_err_t holdResult = gpio_hold_dis(static_cast<gpio_num_t>(STATUS_LED_PIN));
  if (holdResult != ESP_OK) {
    Serial.printf("ERROR: Cannot release LED pin hold (%d).\n", holdResult);
    loggingFailed = true;
  }
  setStatusLed(true);
  if (setenv("TZ", TIMEZONE_RULES, 1) != 0) {
    Serial.println("ERROR: Cannot configure Tallinn timezone.");
    loggingFailed = true;
  }
  tzset();
  openStore();
  loadConfig();
  loadNetConfig();
  loadCarName();
  loadOtaInterval();
  loadDeepSleep();
  loadBattery();
  loadHealth();
  loadTrips();
  analogReadResolution(12);
  analogSetPinAttenuation(BATTERY_PIN, ADC_11db);
  analogReadMilliVolts(BATTERY_PIN);  // initialize calibration before the sampler task uses it
  filesystemReady = LittleFS.begin(false);
  if (!filesystemReady) {
    Serial.println("ERROR: Cannot mount flash. No automatic erase performed.");
    Serial.println("For first use only, send FORMAT ERASE or format it in Settings.");
  } else if (!prepareCsv()) {
    loggingFailed = true;
  } else {
    migrateStarts();
  }
  loadCrank();
  loadHistory();
  restoreClock();
  startSampler();
  startWifi();
  printHelp();
  serviceMonitoring();
  serviceStatusLed();
}

void loop() {
  if (wifiReady) {
    webServer.handleClient();
  }
  while (Serial.available()) {
    const char c = static_cast<char>(Serial.read());
    if (c == '\r') {
      continue;
    }
    if (c == '\n') {
      if (commandOverflow) {
        Serial.println("ERROR: Command too long.");
      } else if (commandLength > 0) {
        command[commandLength] = '\0';
        handleCommand();
      }
      commandLength = 0;
      commandOverflow = false;
    } else if (commandLength < sizeof(command) - 1) {
      command[commandLength++] = c;
    } else {
      commandOverflow = true;
    }
  }
  serviceCrankEvents();
  serviceHotspot();
  serviceNtp();
  serviceMonitoring();
  serviceMqtt();
  serviceOta();
  serviceRestart();
  serviceStatusLed();
  serviceClockCheckpoint();
  delay(10);
}
