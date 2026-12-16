// Demo board: answers the dashboard's /api requests in the browser with sample data,
// so the page runs without hardware. Inlined into demo/index.html by tools/make_demo.py.
(() => {
  const TZ = 'Europe/Tallinn';
  const MIN = 60e3, HOUR = 3600e3, DAY = 86400e3;
  const CYCLE_MS = 660e3;            // 600 s asleep + 60 s awake
  const READINGS_PER_CYCLE = 6;      // one every 10 s while awake
  const pageStart = Date.now();
  const uptimeOffset = 23;           // seconds the "board" was already awake

  // Seeded random numbers, so history stays the same between refreshes.
  function rng(seed) {
    let a = seed >>> 0;
    return () => {
      a = (a + 0x6d2b79f5) >>> 0;
      let t = a;
      t = Math.imul(t ^ (t >>> 15), t | 1);
      t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
      return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
  }
  const hash = n => rng(Math.floor(n) * 2654435761)();
  const between = (r, lo, hi) => lo + r() * (hi - lo);

  // ---- Tallinn time formatting ----
  const partsFmt = new Intl.DateTimeFormat('en-GB', {
    timeZone: TZ, year: 'numeric', month: '2-digit', day: '2-digit',
    hour: '2-digit', minute: '2-digit', second: '2-digit', hourCycle: 'h23', timeZoneName: 'shortOffset'
  });
  function parts(ms) {
    const p = {};
    for (const {type, value} of partsFmt.formatToParts(new Date(ms))) p[type] = value;
    const m = /GMT([+-])(\d+)/.exec(p.timeZoneName || '');
    p.offsetHours = m ? Number(m[2]) * (m[1] === '-' ? -1 : 1) : 2;
    return p;
  }
  const isoLocal = ms => {
    const p = parts(ms);
    return `${p.year}-${p.month}-${p.day}T${p.hour}:${p.minute}:${p.second}+0${p.offsetHours}:00`;
  };
  const dateLocal = ms => { const p = parts(ms); return `${p.year}-${p.month}-${p.day}`; };
  const displayLocal = ms => {
    const p = parts(ms);
    return `${p.year}-${p.month}-${p.day} ${p.hour}:${p.minute}:${p.second} ${p.offsetHours === 3 ? 'EEST' : 'EET'}`;
  };
  const localHour = ms => Number(parts(ms).hour);

  // ---- drives over the last 100 days; none in the last 30 h, so the battery reads as rested ----
  const dayZero = Math.floor(pageStart / DAY) * DAY;
  // Typical Tallinn monthly air temperatures; a battery's crank dip deepens about 0.022 V per °C colder.
  const TALLINN_C = [-4, -5, -1, 5, 11, 15, 18, 17, 12, 6, 1, -2];
  const monthTemp = ms => TALLINN_C[new Date(ms).getMonth()];
  const TEMP_SLOPE = -0.022, DROP_25 = 1.9;
  const dropAt = temp => DROP_25 + TEMP_SLOPE * (temp - 25);
  const drives = [];
  for (let d = 100; d >= 1; d--) {
    const r = rng(dayZero / DAY - d);
    const count = r() < 0.15 ? 0 : r() < 0.6 ? 1 : r() < 0.85 ? 2 : 3;
    const hours = [7.5, 12.5, 17.5].slice(0, count);
    for (const h of hours) {
      const start = dayZero - d * DAY + (h + between(r, -1, 1.5)) * HOUR - 2 * HOUR;
      const length = between(r, 12, 55) * MIN;
      const temp = monthTemp(start) + between(r, -3, 3);
      const before = between(r, 12.52, 12.72);
      drives.push({
        start, end: start + length, temp,
        before, min: before - dropAt(temp) + between(r, -0.1, 0.1),
        belowMs: Math.round(between(r, 110, 180)) * 5, after: between(r, 14.82, 15.12),
        peak: between(r, 14.95, 15.15), captured: r() < 0.8
      });
    }
  }
  const recent = drives.filter(x => x.end < pageStart - 30 * HOUR);
  const lastDrive = recent[recent.length - 1];
  const parkedSince = lastDrive.end;

  // Resting voltage after the last drive: surface charge fades, then a slow 11 mV/day drain.
  function restingVoltage(ms) {
    const hours = (ms - parkedSince) / HOUR;
    const surface = 0.22 * Math.exp(-hours / 0.8);
    const wander = Math.sin(ms / (5 * HOUR) * Math.PI * 2) * 0.003 + Math.sin(ms / (37 * MIN)) * 0.006;
    return 12.725 - 0.011 * hours / 24 + surface + wander + (hash(ms / 1000) - 0.5) * 0.01;
  }

  // Readings follow the real cycle: 6 readings, 10 s apart, at the start of every 11 minutes.
  function readingTimes(count, until) {
    const out = [];
    const phase = (pageStart - uptimeOffset * 1000) % CYCLE_MS;
    let cycle = Math.floor((until - phase) / CYCLE_MS) * CYCLE_MS + phase;
    while (out.length < count) {
      for (let i = READINGS_PER_CYCLE - 1; i >= 0 && out.length < count; i--) {
        const t = cycle + i * 10e3;
        if (t <= until) out.push(t);
      }
      cycle -= CYCLE_MS;
    }
    return out; // newest first
  }
  const latestReadingTime = () => readingTimes(1, Date.now())[0];

  // ---- sample data per endpoint ----
  const settings = {sleep_s: 600, awake_s: 60, measure_s: 10, low_warn_v: 12.0, crank_v: 11.5, calibration: 1.0, deep_sleep_enabled: true, weak_crank_v: 8.8, battery_fitted: '2023-05-10',
                    battery_type: 'agm', capacity_ah: 105, temp_offset_c: 0, temp_sensor: true};
  const profiles = {
    agm: {label: 'AGM', low: 13.6, high: 15.5, warn: 12.0, crank: 11.5, weak: 8.8, rest: [11.80, 11.95, 12.05, 12.15, 12.25, 12.35, 12.45, 12.55, 12.65, 12.75, 12.85]},
    efb: {label: 'EFB', low: 13.6, high: 15.3, warn: 12.0, crank: 11.5, weak: 8.8, rest: [11.90, 12.00, 12.10, 12.18, 12.26, 12.34, 12.42, 12.50, 12.58, 12.65, 12.72]},
    flooded: {label: 'Standard (flooded)', low: 13.5, high: 15.2, warn: 12.0, crank: 11.5, weak: 8.8, rest: [11.89, 11.98, 12.06, 12.15, 12.24, 12.32, 12.40, 12.48, 12.55, 12.62, 12.68]},
    lifepo4: {label: 'Lithium (LiFePO4)', low: 13.9, high: 14.8, warn: 12.8, crank: 12.0, weak: 10.5, flat: true, rest: [10.00, 12.00, 12.80, 12.90, 13.00, 13.05, 13.10, 13.20, 13.30, 13.40, 13.60]}
  };
  const profile = () => profiles[settings.battery_type];
  const soc = v => {
    const t = profile().rest;
    if (v <= t[0]) return 0;
    for (let i = 1; i < t.length; i++) {
      if (v <= t[i]) return Math.round((i - 1 + (v - t[i - 1]) / (t[i] - t[i - 1])) * 10);
    }
    return 100;
  };
  const drainMa = vPerDay => {
    const t = profile().rest;
    return settings.capacity_ah && !profile().flat ? Math.round(vPerDay / (t[10] - t[0]) * settings.capacity_ah * 1000 / 24) : null;
  };
  function battery() {
    const v = restingVoltage(latestReadingTime());
    const charge = soc(v);
    return {type: settings.battery_type, type_label: profile().label, capacity_ah: settings.capacity_ah || null,
            flat_v: profile().rest[1], full_v: profile().rest[10], fitted: settings.battery_fitted,
            age_days: settings.battery_fitted ? Math.floor((Date.now() - Date.parse(settings.battery_fitted)) / DAY) : null,
            life_years: {agm: [5, 7], efb: [4, 6], flooded: [3, 5], lifepo4: [8, 10]}[settings.battery_type],
            state: 'rested', soc: charge,
            ah_to_full: settings.capacity_ah ? Math.round((100 - charge) / 100 * settings.capacity_ah) : null,
            rest_remaining_s: null, low_warning: false, low_warn_v: settings.low_warn_v,
            temp_sensor: true, temp_c: Number((monthTemp(Date.now()) + 0.6 + settings.temp_offset_c).toFixed(1)),
            air_temp_c: Number((monthTemp(Date.now()) - 0.4 + settings.temp_offset_c).toFixed(1))};
  }
  const elapsed = () => Math.floor((Date.now() - pageStart) / 1000);

  function status() {
    const e = elapsed();
    return {
      state: 'monitoring', car_name: 'Demo car', car_slug: 'demo-car', ap_name: 'CarBatteryMonitor-demo-car',
      timezone: TZ, local_time: displayLocal(Date.now()),
      voltage_v: Number(restingVoltage(latestReadingTime()).toFixed(3)),
      measurement_age_s: e % 10, filesystem_ready: true, logging_failed: false,
      uptime_s: uptimeOffset + e, sleep_in_s: 60 - ((uptimeOffset + e) % 60), next_check_in_s: 10 - (e % 10),
      sleep_s: settings.sleep_s, deep_sleep_enabled: settings.deep_sleep_enabled, live_active: live.active(), alerts: [],
      storage_total_bytes: 1441792, storage_used_bytes: 331776 + e * 26, battery: battery()
    };
  }

  function todayStats() {
    const now = Date.now();
    const midnight = now - (localHour(now) * HOUR + (now % HOUR));
    const times = readingTimes(400, now).filter(t => t >= midnight);
    const values = (times.length ? times : [latestReadingTime()]).map(restingVoltage);
    const sum = values.reduce((a, b) => a + b, 0);
    return {
      min_v: Math.min(...values), max_v: Math.max(...values), avg_v: values.length ? sum / values.length : null,
      rested_min_v: Math.min(...values), readings: values.length, starts: 0
    };
  }

  function health() {
    const now = Date.now();
    const restedHours = (now - parkedSince - 2 * HOUR) / HOUR;
    const v = restingVoltage(latestReadingTime());
    const t = todayStats();
    const round = (x, n) => x === null ? null : Number(x.toFixed(n));
    // charging limits moved for the battery temperature, as chargeLimits() in main.cpp
    const shift = profile().flat ? 0 : 0.018 * (25 - Math.min(40, Math.max(0, battery().temp_c)));
    const limits = {low: profile().low + Math.min(0, shift), high: profile().high + shift};
    return {
      battery: battery(),
      charging: {now: false, voltage_v: round(lastDrive.peak - 0.06, 2), peak_v: round(lastDrive.peak, 2), verdict: lastDrive.peak > limits.high ? 'high' : lastDrive.peak < limits.low ? 'low' : 'ok',
                 low_v: round(limits.low, 2), high_v: round(limits.high, 2), since_s: Math.floor((now - parkedSince) / 1000), ripple_v: 0.09, noise_v: 0.06},
      drain: {v_per_day: 0.011, hours: Number(restedHours.toFixed(1)), points: Math.floor(restedHours * 33),
              collecting: true, previous_v_per_day: 0.013,
              days_to_warning: profile().flat ? null : Number(((v - settings.low_warn_v) / 0.011).toFixed(1)), ma: drainMa(0.011), elevated: false},
      drives: driveSummary(), parked: parked(),
      today: {min_v: round(t.min_v, 3), max_v: round(t.max_v, 3), avg_v: round(t.avg_v, 3),
              rested_min_v: round(t.rested_min_v, 3), readings: t.readings, starts: t.starts},
      crank: crankStats(), soh: sohStats(), crank_v: settings.crank_v
    };
  }

  function logsCsv() {
    const rows = readingTimes(50, Date.now()).reverse()
      .map(t => `${isoLocal(t)},${restingVoltage(t).toFixed(3)}`);
    return ['timestamp_local,voltage_v', ...rows].join('\n') + '\n';
  }

  // Cranking health: a reference like a healthy battery's first 20 starts, scored like the board does.
  function crankStats() {
    const k = {ref_starts: 20, ref_size: 20, ref_min: 5, ref_drop_v: 2.45, ref_below_ms: 720,
               temp_slope_v_c: TEMP_SLOPE, ref_drop_25_v: DROP_25 + 0.03, temp_starts: 112, temp_span_c: 31,
               charging_v: settings.battery_type === 'lifepo4' ? 13.7 : 13.2, weak_v: settings.weak_crank_v};
    const drop25 = x => x.before - x.min - TEMP_SLOPE * (x.temp - 25);
    const score = x => {
      const clamp = (v, max) => Math.min(max, Math.max(0, v));
      let sc = 100 - clamp((drop25(x) - k.ref_drop_25_v) / k.ref_drop_25_v * 100, 40) - clamp((x.belowMs - 720) / 720 * 10, 20);
      if (x.min < k.weak_v) sc = Math.min(sc, 35);
      return Math.round(Math.max(0, sc));
    };
    const captured = recent.filter(x => x.captured);
    const scores = captured.slice(-5).map(score).sort((a, b) => a - b);
    k.score = scores.length ? scores[Math.floor(scores.length / 2)] : null;
    k.grade = k.score === null ? null : k.score >= 70 ? 'good' : k.score >= 40 ? 'weak' : 'replace';
    const byMonth = new Map();
    for (let back = 5; back >= 1; back--) {  // earlier months, before this demo's recent starts
      const d = new Date(Date.now() - back * 30 * DAY - 31 * DAY);
      const r = rng(back * 7919);
      const temp = monthTemp(d.getTime()) + between(r, -1, 1), d25 = DROP_25 + between(r, -0.04, 0.04);
      byMonth.set(dateLocal(d.getTime()).slice(0, 7), {starts: Math.round(between(r, 18, 34)),
        avg_drop_v: d25 + TEMP_SLOPE * (temp - 25), avg_temp_c: temp, avg_drop_25_v: d25,
        min_v: 12.6 - d25 - TEMP_SLOPE * (temp - 25) - between(r, 0.15, 0.3), avg_score: Math.round(between(r, 94, 99))});
    }
    for (const x of captured) {
      const key = dateLocal(x.start).slice(0, 7);
      const m = byMonth.get(key) || {starts: 0, drop: 0, drop25: 0, temp: 0, min_v: 99, total: 0};
      if (m.avg_score !== undefined && m.drop === undefined) continue;
      m.starts += 1; m.drop += x.before - x.min; m.drop25 += drop25(x); m.temp += x.temp; m.min_v = Math.min(m.min_v, x.min); m.total += score(x);
      byMonth.set(key, m);
    }
    k.months = [...byMonth.entries()].sort().map(([month, m]) => m.drop === undefined ? {month, ...m}
      : {month, starts: m.starts, avg_drop_v: m.drop / m.starts, avg_temp_c: m.temp / m.starts, avg_drop_25_v: m.drop25 / m.starts,
         min_v: m.min_v, avg_score: Math.round(m.total / m.starts)});
    return k;
  }

  // State of health: a healthy battery about 3.5 years old, a year and more of monthly history.
  function sohStats() {
    const history = [];
    for (let back = 13; back >= 0; back--) {
      const d = new Date(Date.now() - back * 30.4 * DAY);
      const r = rng(back * 104729 + 7);
      const winter = [11, 0, 1].includes(d.getMonth()) ? 1 : 0;
      history.push({month: dateLocal(d.getTime()).slice(0, 7), rests: Math.round(between(r, 6, 14)),
        rest_v: Number((between(r, 12.74, 12.78) - winter * 0.03).toFixed(2)), drains: Math.round(between(r, 4, 9)),
        drain_mv: Math.round(between(r, 9, 13) + winter * 2)});
    }
    const end = profile().rest[7], restNow = history[history.length - 1].rest_v;
    const restSoh = Math.round(Math.max(0, Math.min(100, (restNow - end) / (12.80 - end) * 100)));
    return {score: Math.min(restSoh, 92), months: null, early: false, verdict: 'ok',
      rest: {soh: restSoh, baseline: 12.80, current: restNow, end, per_month: 0.002, months: null, year_on_year: true},
      crank: {soh: 92, baseline: 1.93, current: 1.96, end: 2.70, per_month: 0.002, months: null, year_on_year: true},
      history};
  }

  // Earlier parked periods: each settles within a few hours, as a car that goes to sleep does.
  function parkCsv(limit) {
    const rows = [];
    for (let i = limit; i >= 1; i--) {
      const r = rng(i * 15485863);
      const start = parkedSince - (i * 1.3 + between(r, 0, 0.2)) * DAY;
      const top = between(r, 12.80, 12.90), rest = top - between(r, 0.14, 0.2), tau = between(r, 1.2, 2.2);
      const hours = Math.round(between(r, 9, 24));
      const hourly = [];
      for (let h = 0; h < 24; h++) hourly.push(h < hours ? (rest + (top - rest) * Math.exp(-h / tau) - h * 0.0006).toFixed(2) : '');
      const settled = Math.round(tau * 2.3);
      rows.push(`${isoLocal(start)},${hours.toFixed(1)},${settled},${between(r, 0.6, 2.4).toFixed(1)},asleep,${hourly[0]},${hourly[hours - 1]},${hourly.join(';')}`);
    }
    return ['parked_local,parked_h,settled_h,early_mv_h,verdict,start_v,lowest_v,hourly_v', ...rows].join('\n') + '\n';
  }

  function startsCsv(limit) {
    const rows = recent.slice(-limit).map(x => x.captured
      ? `${isoLocal(x.start)},captured,${x.before.toFixed(2)},${x.min.toFixed(2)},${x.belowMs},${x.after.toFixed(2)},${x.temp.toFixed(1)}`
      : `${isoLocal(x.start)},inferred,${x.before.toFixed(2)},,,${x.after.toFixed(2)},${x.temp.toFixed(1)}`);
    return ['timestamp_local,type,before_v,min_v,below_ms,after_v,battery_temp_c', ...rows].join('\n') + '\n';
  }

  function dailyCsv(days) {
    const rows = [];
    const today = dateLocal(Date.now());
    for (let d = days; d >= 1; d--) {
      const date = dateLocal(Date.now() - d * DAY);
      if (date === today) continue;
      const r = rng(Number(date.replaceAll('-', '')));
      const dayDrives = recent.filter(x => dateLocal(x.start) === date);
      const rest = between(r, 12.58, 12.70);
      const min = dayDrives.length ? Math.min(...dayDrives.map(x => x.min)) : rest - between(r, 0.01, 0.04);
      const max = dayDrives.length ? Math.max(...dayDrives.map(x => x.peak)) : rest + between(r, 0.02, 0.15);
      const avg = rest + dayDrives.length * between(r, 0.02, 0.06) + 0.03;
      rows.push(`${date},${min.toFixed(3)},${max.toFixed(3)},${avg.toFixed(3)},${(rest - 0.02).toFixed(3)},${Math.round(between(r, 770, 790))},${dayDrives.length}`);
    }
    return ['date,min_v,max_v,avg_v,rested_min_v,readings,starts', ...rows].join('\n') + '\n';
  }

  function tripsCsv(limit) {
    const rows = recent.slice(-limit).map(x => {
      const minutes = Math.round((x.end - x.start) / MIN);
      return `${isoLocal(x.start)},drive,${minutes},${x.peak.toFixed(2)},${(x.peak - between(rng(x.start), 0.05, 0.12)).toFixed(2)},${x.before.toFixed(2)}`;
    });
    return ['timestamp_local,type,minutes,peak_v,avg_v,before_v', ...rows].join('\n') + '\n';
  }

  // Same checks as the firmware: hourly averages since parking, when they level off,
  // and the fall rate 3 to 8 h after parking.
  function parked() {
    const now = Date.now();
    const count = Math.min(48, Math.floor((now - parkedSince) / HOUR) + 1);
    const hours = [];
    for (let h = 0; h < count; h++) {
      let sum = 0, n = 0;
      for (let t = parkedSince + h * HOUR + 5 * MIN; t < Math.min(parkedSince + (h + 1) * HOUR, now); t += 11 * MIN) {
        sum += restingVoltage(t);
        n++;
      }
      hours.push(n ? Number((sum / n).toFixed(3)) : null);
    }
    let settled = null;
    for (let h = 1; h + 2 < hours.length; h++) {
      if ((hours[h] - hours[h + 1]) * 1000 < 3 && (hours[h + 1] - hours[h + 2]) * 1000 < 3) { settled = h; break; }
    }
    const pts = hours.slice(3, 9).map((v, i) => [i + 3.5, v]).filter(pt => pt[1] !== null);
    let early = null;
    if (pts.length >= 3) {
      const n = pts.length, st = pts.reduce((a, q) => a + q[0], 0), sv = pts.reduce((a, q) => a + q[1], 0);
      const stt = pts.reduce((a, q) => a + q[0] * q[0], 0), stv = pts.reduce((a, q) => a + q[0] * q[1], 0);
      early = Number((-(n * stv - st * sv) / (n * stt - st * st) * 1000).toFixed(1));
    }
    return {since_s: Math.floor((now - parkedSince) / 1000), hours, settled_h: settled, early_mv_h: early,
            verdict: early === null ? null : early > 8 ? 'awake' : 'ok', awake_mv_h: 8,
            previous: {settled_h: 3, early_mv_h: 1.4}};
  }

  function driveSummary() {
    const now = Date.now();
    const week = recent.filter(x => now - x.start < 7 * DAY).map(x => Math.round((x.end - x.start) / MIN));
    const last = recent[recent.length - 1];
    return {driving_now: false, current_min: null,
            week: {count: week.length, short: week.filter(m => m < 10).length,
                   minutes: week.reduce((a, b) => a + b, 0), longest_min: Math.max(0, ...week)},
            mostly_short: false, short_min: 10,
            last: {start: isoLocal(last.start), minutes: Math.round((last.end - last.start) / MIN), charger: false}};
  }

  function network() {
    const e = elapsed();
    return {
      ap: {name: 'CarBatteryMonitor-demo-car', address: '192.168.4.1', clients: 1},
      hotspot: {configured: true, name: 'Car hotspot', state: 'connected', address: '192.168.43.27', local_name: 'battery-demo-car.local',
                rssi: -50 - Math.round(hash(Math.floor(e / 5)) * 6), connected_s: uptimeOffset + e - 4,
                retry_s: null, clock_synced_s: uptimeOffset + e - 3},
      mqtt: {configured: true, host: 'mqtt.example.com', port: 8883, tls: true, connected: true, error: 0, tried: true,
             connected_s: uptimeOffset + e - 2, published_s: e % 10, topic: 'car_battery/car_battery_a1b2c3/state'}
    };
  }

  // ---- live: 5 ms steps; every 45 s an engine start, about 15 s of charging, then engine off ----
  const STEP_MS = 5;
  const liveStart = Date.now();
  const live = {
    lastPoll: 0,
    active() { return Date.now() - this.lastPoll < 5000; },
    seq() { return Math.floor((Date.now() - liveStart) / STEP_MS); }
  };
  function liveVolts(seq) {
    const t = (seq * STEP_MS / 1000) % 45;   // seconds into the 45 s scene
    const rest = restingVoltage(Date.now());
    if (t < 4) return rest;
    if (t < 4.4) return rest - (t - 4) * 0.5;                           // ignition on: pumps and glow plugs
    if (t < 4.5) return 10.1 + (hash(seq) - 0.5) * 0.3;                 // crank
    if (t < 5.2) return 10.1 + (t - 4.5) / 0.7 * 1.7 + Math.sin(t * 60) * 0.12;
    if (t < 8.5) return 11.82 + (t - 5.2) * 0.07;                       // running, charging not started yet
    if (t < 9.3) return 12.05 + (t - 8.5) / 0.8 * 3.0;                  // charging ramps up
    if (t < 25) return 15.08 + Math.sin(t * 0.9) * 0.025;
    return 12.92 - (t - 25) * 0.006;                                    // engine off, surface charge
  }
  function liveResponse(since) {
    const seq = live.seq();
    let from = since === null || since > seq ? seq : since;
    if (seq - from > 600) from = seq - 600;
    const b = [];
    for (let i = from; i < seq; i++) {
      const v = liveVolts(i);
      const charging = v > 13;
      const spread = (charging ? 0.09 : 0.05) * (0.6 + hash(i * 7) * 0.8);
      const avg = v + (hash(i * 3) - 0.5) * 0.02;
      b.push(Math.round((avg - spread / 2) * 1000), Math.round((avg + spread / 2) * 1000), Math.round(avg * 1000));
    }
    return {from, seq, step_us: STEP_MS * 1000, rate: 18400 + Math.round(hash(seq / 200) * 900), b, c: []};
  }

  const firmware = {auto: true, intervalH: 6, checkedAt: pageStart - 2 * HOUR - 14 * MIN};

  // ---- request routing ----
  const json = body => new Response(JSON.stringify(body), {status: 200, headers: {'Content-Type': 'application/json'}});
  const text = (body, status = 200, type = 'text/plain') => new Response(body, {status, headers: {'Content-Type': type}});
  const realFetch = window.fetch.bind(window);

  async function handle(url, options) {
    const method = (options.method || 'GET').toUpperCase();
    const form = options.body instanceof URLSearchParams ? options.body : new URLSearchParams(options.body || '');
    await new Promise(resolve => setTimeout(resolve, 40 + Math.random() * 80)); // feels like a network
    switch (url.pathname) {
      case '/api/status': return json(status());
      case '/api/health': return json(health());
      case '/api/network': return json(network());
      case '/api/logs': return text(logsCsv(), 200, 'text/csv');
      case '/api/starts': return text(startsCsv(40), 200, 'text/csv');
      case '/api/daily': return text(dailyCsv(90), 200, 'text/csv');
      case '/api/trips': return text(tripsCsv(30), 200, 'text/csv');
      case '/api/park': return text(parkCsv(12), 200, 'text/csv');
      case '/api/live':
        live.lastPoll = Date.now();
        return json(liveResponse(url.searchParams.has('since') ? Number(url.searchParams.get('since')) : null));
      case '/api/settings':
        if (method === 'POST') {
          const n = key => Number(form.get(key));
          if (form.has('sleep_s')) settings.sleep_s = n('sleep_s');
          if (form.has('awake_s')) settings.awake_s = n('awake_s');
          if (form.has('measure_s')) settings.measure_s = n('measure_s');
          if (form.has('low_warn_v')) settings.low_warn_v = n('low_warn_v');
          if (form.has('crank_v')) settings.crank_v = n('crank_v');
          if (form.has('weak_crank_v')) settings.weak_crank_v = n('weak_crank_v');
          if (form.has('deep_sleep')) settings.deep_sleep_enabled = form.get('deep_sleep') === '1';
          const type = form.get('battery_type');
          if (profiles[type] && type !== settings.battery_type) {
            const from = profile(), to = profiles[type];
            if (!form.has('low_warn_v') && settings.low_warn_v === from.warn) settings.low_warn_v = to.warn;
            if (!form.has('crank_v') && settings.crank_v === from.crank) settings.crank_v = to.crank;
            if (!form.has('weak_crank_v') && settings.weak_crank_v === from.weak) settings.weak_crank_v = to.weak;
            settings.battery_type = type;
          }
          if (form.has('capacity_ah')) settings.capacity_ah = n('capacity_ah');
          if (form.has('battery_fitted')) settings.battery_fitted = form.get('battery_fitted') || null;
        }
        return json(settings);
      case '/api/calibrate':
        if (form.has('reset')) settings.calibration = 1;
        else {
          const actual = Number(form.get('actual'));
          if (!(actual >= 5 && actual <= 20)) return text('Enter the multimeter reading in volts (5-20 V).', 400);
          const factor = settings.calibration * actual / restingVoltage(Date.now());
          if (factor < 0.8 || factor > 1.2) return text('That would change readings by more than 20%. Check the multimeter and wiring.', 400);
          settings.calibration = Number(factor.toFixed(4));
        }
        return json(settings);
      case '/api/calibrate-temp':
        if (form.has('reset')) settings.temp_offset_c = 0;
        else {
          const actual = Number(form.get('actual'));
          if (!(actual >= -40 && actual <= 60)) return text('Enter the thermometer reading in °C (-40 to 60).', 400);
          const offset = actual - (monthTemp(Date.now()) - 0.4);
          if (Math.abs(offset) > 15) return text('That would correct the sensor by more than 15 °C. Check the thermometer and where the sensor sits.', 400);
          settings.temp_offset_c = Number(offset.toFixed(1));
        }
        return json(settings);
      case '/api/clock': return text('Clock set and saved (Europe/Tallinn display).');
      case '/api/update':
        if (method === 'POST' && form.get('action') === 'auto') firmware.auto = form.get('value') === '1';
        else if (method === 'POST' && form.get('action') === 'interval') {
          const hours = Number(form.get('value'));
          if (!(Number.isInteger(hours) && hours >= 1 && hours <= 168)) return text('Check every 1 to 168 hours.', 400);
          firmware.intervalH = hours;
        }
        else if (method === 'POST' && form.get('action') === 'check') firmware.checkedAt = Date.now();
        else if (method === 'POST') return text('Not available in the demo: there is no board to update.', 403);
        return json({version: 'v1.0.0', release_build: true, repo: 'rannorandmaa/BatteryMonitor', auto: firmware.auto,
                     interval_h: firmware.intervalH, interval_min_h: 1, interval_max_h: 168,
                     next_check_s: firmware.auto ? Math.max(0, Math.floor((firmware.checkedAt + firmware.intervalH * HOUR - Date.now()) / 1000)) : null,
                     online: true, latest: 'v1.0.0', newer: false, checked_s: Math.floor((Date.now() - firmware.checkedAt) / 1000),
                     status: 'up_to_date', message: ''});
      case '/api/firmware': return text('Not available in the demo: there is no board to update.', 403);
      case '/api/crank/reset': return text('Not available in the demo: it keeps its sample history.', 403);
      case '/api/connections':
        if (method === 'POST') return text('Not available in the demo: the sample board keeps its connections.', 403);
        return json({car_name: 'Demo car', ap_name: 'CarBatteryMonitor-demo-car', ap_password_default: false, hotspot_ssid: 'Car hotspot',
                     hotspot_password_set: true, mqtt_host: 'mqtt.example.com', mqtt_port: 8883, mqtt_tls: true,
                     mqtt_user: 'car', mqtt_password_set: true});
      case '/api/logs/clear':
      case '/api/format': return text('Not available in the demo: the sample data cannot be erased.', 403);
      case '/voltages.csv': return text(logsCsv(), 200, 'text/csv');
      case '/starts.csv': return text(startsCsv(1000), 200, 'text/csv');
      case '/daily.csv': return text(dailyCsv(90), 200, 'text/csv');
      case '/trips.csv': return text(tripsCsv(1000), 200, 'text/csv');
      case '/park.csv': return text(parkCsv(40), 200, 'text/csv');
      default: return text('Not found.', 404);
    }
  }

  window.fetch = (input, options = {}) => {
    const url = new URL(typeof input === 'string' ? input : input.url, location.href);
    const known = url.pathname.startsWith('/api/') || /^\/(voltages|starts|daily|trips)\.csv$/.test(url.pathname);
    if (url.origin !== location.origin || !known) return realFetch(input, options);
    if (options.signal && options.signal.aborted) return Promise.reject(new DOMException('Aborted', 'AbortError'));
    return handle(url, options);
  };

  // CSV download links point at the board; build the files here instead.
  document.addEventListener('click', async event => {
    const link = event.target.closest && event.target.closest('a[download]');
    if (!link || !/^\/(voltages|starts|daily|trips)\.csv$/.test(link.getAttribute('href'))) return;
    event.preventDefault();
    const response = await handle(new URL(link.getAttribute('href'), location.href), {});
    const blob = new Blob([await response.text()], {type: 'text/csv'});
    const temp = document.createElement('a');
    temp.href = URL.createObjectURL(blob);
    temp.download = link.getAttribute('download');
    document.body.append(temp);
    temp.click();
    temp.remove();
    setTimeout(() => URL.revokeObjectURL(temp.href), 1000);
  }, true);
})();
