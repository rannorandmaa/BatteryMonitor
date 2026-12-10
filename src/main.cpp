#include <Arduino.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <WebServer.h>
#include "web_ui.h"
#include "wifi_secrets.h"
#include <driver/gpio.h>
#include <esp_littlefs.h>
#include <esp_sleep.h>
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

// 1 = deep sleep between cycles (normal use). 0 = stay awake with Wi-Fi on for
// the sleep length instead (testing; keeps USB power banks switched on).
// Change here or override per build with -DENABLE_DEEP_SLEEP=0 in platformio.ini.
#ifndef ENABLE_DEEP_SLEEP
#define ENABLE_DEEP_SLEEP 1
#endif

namespace {
constexpr bool DEEP_SLEEP_ENABLED = ENABLE_DEEP_SLEEP != 0;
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
constexpr float CHARGING_VOLTAGE = 13.2f;      // at or above: engine running or charger on
constexpr float CHARGING_LOW_VOLTAGE = 13.4f;  // charging below this: undercharging
constexpr float CHARGING_HIGH_VOLTAGE = 14.8f; // charging above this: overcharging
constexpr time_t REST_SECONDS = 2 * 3600;      // after charging, voltage settles for ~2 h
constexpr uint32_t CRANK_MARGIN_MV = 300;      // a dip must start this far above the threshold
constexpr uint32_t CRANK_END_MS = 300;         // dip over after this long above the threshold
constexpr uint32_t CRANK_AFTER_MS = 3000;      // "after" voltage measured this long after the dip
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
constexpr char STARTS_HEADER[] = "timestamp_local,type,before_v,min_v,below_ms,after_v\n";
constexpr char DAILY_PATH[] = "/daily.csv";
constexpr char DAILY_VFS_PATH[] = "/littlefs/daily.csv";
constexpr char DAILY_HEADER[] = "date,min_v,max_v,avg_v,rested_min_v,readings,starts\n";
constexpr char UTC_BACKUP_VFS_PATH[] = "/littlefs/voltages-utc.csv";
constexpr char AP_NAME[] = "CarBatteryMonitor";
constexpr char TIMEZONE_NAME[] = "Europe/Tallinn";
constexpr char TIMEZONE_RULES[] = "EET-2EEST,M3.5.0/3,M10.5.0/4";
static_assert(sizeof(AP_PASSWORD) - 1 >= 8 && sizeof(AP_PASSWORD) - 1 <= 63,
              "Wi-Fi password must contain 8-63 characters.");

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
constexpr Range LOW_WARN_RANGE = {11000, 12600};
constexpr Range CRANK_RANGE = {8000, 12500};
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
  float chargeVoltage;              // latest charging reading, NAN if none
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
volatile uint32_t liveLastRequestMs = 0;
volatile bool liveRequested = false;
TaskHandle_t samplerTask = nullptr;
QueueHandle_t crankQueue = nullptr;

bool clockReady() {
  return clockWasSet && time(nullptr) >= MIN_TIMESTAMP;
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
                config.measureSeconds, DEEP_SLEEP_ENABLED ? "deep sleep" : "idle (deep sleep DISABLED)",
                config.sleepSeconds);
  Serial.println("At <=1V: stay awake, flash LED, recheck regularly; no CSV rows.");
  Serial.println("DUMP - print CSV between BEGIN CSV and END CSV");
  Serial.println("FORMAT ERASE - erase ALL stored logs and initialize flash");
  Serial.println("HELP - show commands");
  Serial.println("Password-protected Wi-Fi: CarBatteryMonitor; dashboard: http://192.168.4.1");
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

bool isRested(time_t now) {
  return !health.charging &&
         (health.lastChargeEpoch == 0 || now - health.lastChargeEpoch >= REST_SECONDS);
}

// Resting voltage to charge, 12 V flooded lead-acid at about 25 °C.
float stateOfCharge(float voltage) {
  static const float table[][2] = {{11.31f, 0}, {11.51f, 10}, {11.66f, 20}, {11.81f, 30},
                                   {11.96f, 40}, {12.10f, 50}, {12.24f, 60}, {12.37f, 70},
                                   {12.50f, 80}, {12.62f, 90}, {12.73f, 100}};
  constexpr size_t count = sizeof(table) / sizeof(table[0]);
  if (voltage <= table[0][0]) {
    return 0;
  }
  for (size_t i = 1; i < count; ++i) {
    if (voltage <= table[i][0]) {
      const float f = (voltage - table[i - 1][0]) / (table[i][0] - table[i - 1][0]);
      return table[i - 1][1] + f * (table[i][1] - table[i - 1][1]);
    }
  }
  return 100;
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
  char row[112];
  snprintf(row, sizeof(row), "%s,%s,%s,%s,%s,%.2f\n", timestamp, type, beforeText, minText,
           belowText, after);
  if (appendCsvRow(STARTS_VFS_PATH, STARTS_HEADER, row)) {
    Serial.print("Start logged: ");
    Serial.print(row);
  }
  rollDay(when);
  ++health.dayStarts;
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

// Called with every logged reading.
void updateHealth(float voltage) {
  const time_t now = time(nullptr);
  rollDay(now);
  const bool charging = voltage >= CHARGING_VOLTAGE;
  const uint32_t ripple = ripplePpMv.load();
  if (charging) {
    if (!health.charging) {
      // Charging began. If the dip wasn't captured, the start happened while asleep.
      const bool captured = capturedStartSeen && millis() - lastCapturedStartMs < CAPTURED_START_WINDOW_MS;
      if (!captured && filesystemReady) {
        logStart(now, "inferred", health.lastRestVoltage, NAN, 0, voltage);
      }
      const float rate = drainRate();
      if (!std::isnan(rate)) {
        health.previousDrain = rate;
      }
      resetDrain();
    }
    health.lastChargeEpoch = now;
    health.chargeVoltage = voltage;
    if (ripple > 0) {
      health.rippleMv = ripple;
    }
  } else {
    health.lastRestVoltage = voltage;
  }
  const bool stateChanged = charging != health.charging;
  health.charging = charging;

  if (isRested(now)) {
    if (health.drainPoints == 0) {
      health.drainStartEpoch = now;
    }
    const double t = (now - health.drainStartEpoch) / 3600.0;
    if (t < 0 || t > 24 * 60) {
      resetDrain();  // clock jumped or the car stood for months
    } else {
      const double v = voltage - 12.0;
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
}

// Shared by /api/status and /api/health.
void appendBatteryJson(String &body) {
  const time_t now = time(nullptr);
  const char *state = "unknown";
  String soc = "null";
  String restRemaining = "null";
  if (voltageChecked && voltagePresent) {
    if (lastVoltage >= CHARGING_VOLTAGE) {
      state = "charging";
    } else if (clockReady() && health.lastChargeEpoch != 0 &&
               now - health.lastChargeEpoch < REST_SECONDS) {
      state = "settling";
      restRemaining = String(static_cast<long>(health.lastChargeEpoch + REST_SECONDS - now));
    } else {
      state = "rested";
      soc = String(stateOfCharge(lastVoltage), 0);
    }
  }
  body += "\"battery\":{\"state\":\"";
  body += state;
  body += "\",\"soc\":";
  body += soc;
  body += ",\"rest_remaining_s\":";
  body += restRemaining;
  body += ",\"low_warning\":";
  body += voltageChecked && voltagePresent && lastVoltage < CHARGING_VOLTAGE &&
                  lastVoltage * 1000 < config.lowWarnMv
              ? "true" : "false";
  body += ",\"low_warn_v\":";
  body += String(config.lowWarnMv / 1000.0f, 2);
  body += '}';
}

// ---- deep sleep and the monitoring cycle ----
void enterDeepSleep() {
  if (!saveClock()) {
    loggingFailed = true;
    Serial.println("Logging stopped; clock checkpoint failed before sleep.");
    return;
  }
  saveHealth();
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
  } else if (cycleComplete) {
    cycleActive = false;
    if (DEEP_SLEEP_ENABLED) {
      enterDeepSleep();
      return;
    }
    saveHealth();
    simulatedSleepActive = true;
    simulatedSleepStartedMs = now;
    Serial.printf("Deep sleep disabled; staying awake for %u seconds.\n", config.sleepSeconds);
    return;
  }
  updateHealth(voltage);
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
  body += "\",\"timezone\":\"";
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
  body += DEEP_SLEEP_ENABLED ? "true" : "false";
  body += ",\"live_active\":";
  body += liveActive() ? "true" : "false";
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

void handleWebHealth() {
  const time_t now = time(nullptr);
  const float drain = drainRate();
  String body;
  body.reserve(1024);
  body = "{";
  appendBatteryJson(body);
  // charging system: now, or from the last drive
  const bool chargingNow = voltageChecked && lastVoltage >= CHARGING_VOLTAGE;
  const float chargeV = chargingNow ? lastVoltage : health.chargeVoltage;
  const char *verdict = std::isnan(chargeV) ? nullptr :
                        chargeV < CHARGING_LOW_VOLTAGE ? "low" :
                        chargeV > CHARGING_HIGH_VOLTAGE ? "high" : "ok";
  body += ",\"charging\":{\"now\":";
  body += chargingNow ? "true" : "false";
  body += ",\"voltage_v\":";
  body += jsonNumber(chargeV, 2);
  body += ",\"verdict\":";
  body += verdict ? String("\"") + verdict + "\"" : String("null");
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
  if (!std::isnan(drain) && drain > 0.002f && voltageChecked && lastVoltage > warn) {
    days = (lastVoltage - warn) / drain;
  }
  body += ",\"days_to_warning\":";
  body += jsonNumber(days, 1);
  const bool elevated = !std::isnan(drain) && !std::isnan(health.previousDrain) && drain > 0.05f &&
                        drain > health.previousDrain * 2 && drain > health.previousDrain + 0.03f;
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
  body += "},\"crank_v\":";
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
  body += ",\"deep_sleep_enabled\":";
  body += DEEP_SLEEP_ENABLED ? "true" : "false";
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
  if (!ok || !configValid(next)) {
    sendWebError(400, "Out of range. Sleep 60-3600 s, awake 20-600 s, readings every 5-60 s and "
                      "shorter than awake, warning 11.0-12.6 V, crank threshold 8.0-12.5 V.");
    return;
  }
  const Config previous = config;
  config = next;
  if (!saveConfig()) {
    config = previous;
    sendWebError(500, "Cannot save settings.");
    return;
  }
  applyConfig();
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
  for (const char *path : {CSV_VFS_PATH, OLD_CSV_VFS_PATH, STARTS_VFS_PATH, DAILY_VFS_PATH}) {
    if (unlink(path) != 0 && errno != ENOENT) {
      sendWebError(500, "Cannot delete a log file.");
      return;
    }
  }
  resetDay(health.dayKey);
  saveHealth();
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
  if (!WiFi.mode(WIFI_AP) || !WiFi.softAPConfig(address, address, mask) ||
      !WiFi.softAP(AP_NAME, AP_PASSWORD)) {
    Serial.println("ERROR: Cannot start Wi-Fi access point; serial monitoring remains available.");
    if (!WiFi.mode(WIFI_OFF)) {
      Serial.println("ERROR: Cannot turn off Wi-Fi after access point failure.");
    }
    return;
  }
  webServer.on("/", HTTP_GET, []() {
    webServer.sendHeader("Cache-Control", "no-store");
    webServer.send_P(200, "text/html; charset=utf-8", WEB_PAGE);
  });
  webServer.on("/api/status", HTTP_GET, handleWebStatus);
  webServer.on("/api/health", HTTP_GET, handleWebHealth);
  webServer.on("/api/logs", HTTP_GET, []() { sendCsvTail(CSV_VFS_PATH, CSV_HEADER, 50); });
  webServer.on("/api/starts", HTTP_GET, []() { sendCsvTail(STARTS_VFS_PATH, STARTS_HEADER, 40); });
  webServer.on("/api/daily", HTTP_GET, []() { sendCsvTail(DAILY_VFS_PATH, DAILY_HEADER, 90); });
  webServer.on("/api/live", HTTP_GET, handleWebLive);
  webServer.on("/api/clock", HTTP_POST, handleWebClock);
  webServer.on("/api/settings", HTTP_GET, handleWebSettingsGet);
  webServer.on("/api/settings", HTTP_POST, handleWebSettingsPost);
  webServer.on("/api/calibrate", HTTP_POST, handleWebCalibrate);
  webServer.on("/api/logs/clear", HTTP_POST, handleWebClearLogs);
  webServer.on("/api/format", HTTP_POST, handleWebFormat);
  webServer.on("/voltages.csv", HTTP_GET, handleWebDownload);
  webServer.on("/starts.csv", HTTP_GET, []() { sendFileDownload(STARTS_PATH, STARTS_VFS_PATH, "starts.csv"); });
  webServer.on("/daily.csv", HTTP_GET, []() { sendFileDownload(DAILY_PATH, DAILY_VFS_PATH, "daily.csv"); });
  webServer.onNotFound([]() { sendWebError(404, "Not found."); });
  webServer.begin();
  wifiReady = true;
  Serial.println("Password-protected Wi-Fi CarBatteryMonitor ready: http://192.168.4.1");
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
  loadHealth();
  analogReadResolution(12);
  analogSetPinAttenuation(BATTERY_PIN, ADC_11db);
  analogReadMilliVolts(BATTERY_PIN);  // initialize calibration before the sampler task uses it
  filesystemReady = LittleFS.begin(false);
  if (!filesystemReady) {
    Serial.println("ERROR: Cannot mount flash. No automatic erase performed.");
    Serial.println("For first use only, send FORMAT ERASE or format it in Settings.");
  } else if (!prepareCsv()) {
    loggingFailed = true;
  }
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
  serviceMonitoring();
  serviceStatusLed();
  serviceClockCheckpoint();
  delay(10);
}
