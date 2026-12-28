#pragma once

constexpr char WEB_PAGE[] PROGMEM = R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="description" content="Live voltage, monitoring state and recent logs from the car battery monitor on its local Wi-Fi.">
<title>Car battery monitor</title>
<style>
/* Hallmark · shape: app screen · genre: modern-minimal · theme: Console (deal 1/3, seed local-offline-dashboard-car-9bb9·64818738·2026-12-08·r0) · redesign: full
 * nav: top bar, the title and a live connection chip · signature: the reading at display size beside a trace of the last 50 logs · states: loading, empty, error, full, offline · console: graphite, system faces (the board has no internet for web fonts)
 * axes: dark/grotesk-sans/chromatic-amber · posture: restrained · contrast: pass · v2.0.0 */
/* Hallmark · pre-emit critique: P4 H5 E4 S4 R4 V4 · weakest: P, a status page argues little; it says one thing loudly, the voltage, and lets the rest sit back */
:root {
  color-scheme: dark;
  --space-3xs: 2px; --space-2xs: 4px; --space-xs: 8px; --space-sm: 12px; --space-md: 16px; --space-lg: 24px; --space-xl: 40px; --space-2xl: 64px; --space-3xl: 96px;
  --text-xs: 0.75rem; --text-sm: 0.875rem; --text-md: 1rem; --text-lg: 1.2rem; --text-xl: 1.44rem; --text-2xl: 1.728rem;
  --text-reading: clamp(3.25rem, 2rem + 6vw, 6rem);
  --ease-out: cubic-bezier(0.16, 1, 0.3, 1);
  --dur-micro: 120ms; --dur-short: 220ms;
  --container: 75rem; --gutter: 40px; --gap-columns: 32px;
  --z-sticky: 200;
  --color-paper: oklch(17% 0.008 250); --color-paper-2: oklch(21% 0.009 250); --color-paper-3: oklch(13.5% 0.007 250);
  --color-ink: oklch(95% 0.005 250); --color-ink-2: oklch(83% 0.008 250); --color-muted: oklch(71% 0.01 250);
  --color-rule: oklch(31% 0.01 250); --color-rule-2: oklch(42% 0.012 250);
  --color-accent: oklch(82% 0.15 80); --color-accent-ink: oklch(18% 0.04 75); --color-accent-hover: oklch(87% 0.13 82); --color-focus: oklch(82% 0.15 80);
  --color-cool: oklch(77% 0.12 245); --color-cool-soft: oklch(29% 0.05 245);
  --color-ok: oklch(76% 0.15 150); --color-ok-soft: oklch(24.5% 0.03 150); --color-bad: oklch(70% 0.17 25); --color-bad-soft: oklch(24.5% 0.035 25);
  --font-body: system-ui, -apple-system, "Segoe UI", Roboto, sans-serif;
  --font-measured: ui-monospace, "SF Mono", "Cascadia Mono", Consolas, "Roboto Mono", monospace;
  --radius-card: 10px; --radius-pill: 6px; --radius-chip: 4px; --rule-hair: 1px;
  --tracking-display: -0.02em;
}
*, *::before, *::after { box-sizing: border-box; }
html, body { overflow-x: clip; }
html { scrollbar-color: var(--color-muted) var(--color-paper); }
body { margin: 0; background: var(--color-paper); color: var(--color-ink); font-family: var(--font-body); font-size: var(--text-md); line-height: 1.55; -webkit-font-smoothing: antialiased; }
::selection { background: color-mix(in oklab, var(--color-accent) 25%, transparent); }
:focus-visible { outline: 2px solid var(--color-focus); outline-offset: 2px; }
a { color: inherit; }
h1, h2 { margin: 0; font-weight: 500; letter-spacing: var(--tracking-display); line-height: 1.15; overflow-wrap: break-word; min-width: 0; text-wrap: balance; }
h1 { font-size: var(--text-lg); letter-spacing: 0; }
.unit { margin-left: 0.18em; font-size: 0.5em; color: var(--color-muted); letter-spacing: 0; }
h2 { font-size: var(--text-xl); }
p { margin: 0; text-wrap: pretty; }
dl, dd { margin: 0; }
[hidden] { display: none !important; }
button { font: inherit; }
.container { width: 100%; max-width: var(--container); margin-inline: auto; padding-inline: var(--gutter); }

/* top bar */
.bar { border-bottom: var(--rule-hair) solid var(--color-rule); background: var(--color-paper-3); }
.bar__in { display: grid; grid-template-columns: minmax(0, 1fr) auto auto; grid-template-areas: "title tabs status"; align-items: center; gap: var(--space-sm) var(--space-lg); min-height: 72px; padding-block: var(--space-sm); }
.bar__title { grid-area: title; min-width: 0; }
.bar__in .tabs { grid-area: tabs; }
.bar__in .chip { grid-area: status; justify-self: end; }
.sub { font-size: var(--text-sm); color: var(--color-muted); }
/* connection: a status lamp, like a warning light on the cluster */
.chip { display: inline-flex; align-items: center; gap: var(--space-xs); min-height: 32px; color: var(--color-muted); font-size: var(--text-sm); white-space: nowrap; transition: color var(--dur-short) var(--ease-out); }
.chip::before { content: ""; width: 8px; height: 8px; border-radius: 50%; background: var(--color-rule-2); transition: background-color var(--dur-short) var(--ease-out); }
.chip[data-state="online"] { color: var(--color-ink-2); }
.chip[data-state="online"]::before { background: var(--color-ok); }
.chip[data-state="offline"] { color: var(--color-bad); }
.chip[data-state="offline"]::before { background: var(--color-bad); }

.tabs { display: flex; gap: var(--space-3xs); padding: var(--space-3xs); border: var(--rule-hair) solid var(--color-rule-2); border-radius: var(--radius-pill); background: var(--color-paper-2); }
.tab { display: inline-flex; align-items: center; min-height: 32px; padding: 0 var(--space-md); border-radius: var(--radius-chip); color: var(--color-muted); font-size: var(--text-sm); font-weight: 500; text-decoration: none; transition: background-color var(--dur-short) var(--ease-out), color var(--dur-short) var(--ease-out); }
.tab[aria-current="page"] { background: var(--color-accent); color: var(--color-accent-ink); }
@media (hover: hover) { .tab:not([aria-current]):hover { color: var(--color-ink); } }

main { display: grid; gap: var(--space-xl); padding-block: var(--space-xl) var(--space-2xl); }
.view { display: grid; gap: var(--space-xl); }

/* live view */
.live__head { display: grid; gap: var(--space-lg); }
.live__head h2 { margin-bottom: var(--space-xs); }
.live__head .meta { max-width: 70ch; }
.live__controls { display: flex; flex-wrap: wrap; justify-content: space-between; gap: var(--space-xs); }
.live__actions { display: flex; flex-wrap: wrap; gap: var(--space-xs); }
.seg { display: inline-flex; }
.seg .btn { border-radius: 0; }
.seg .btn + .btn { margin-left: calc(-1 * var(--rule-hair)); }
.seg .btn:first-child { border-radius: var(--radius-pill) 0 0 var(--radius-pill); }
.seg .btn:last-child { border-radius: 0 var(--radius-pill) var(--radius-pill) 0; }
.seg .btn[aria-pressed="true"] { position: relative; z-index: 1; border-color: var(--color-cool); background: var(--color-cool-soft); color: var(--color-ink); }
.live__stats { display: grid; grid-template-columns: repeat(4, minmax(0, 1fr)); gap: var(--rule-hair); background: var(--color-rule); border: var(--rule-hair) solid var(--color-rule); border-radius: var(--radius-card); overflow: hidden; }
.live__stats > div { display: grid; align-content: start; gap: var(--space-2xs); padding: var(--space-lg); background: var(--color-paper-2); }
.live__stats dt { font-size: var(--text-sm); font-weight: 500; color: var(--color-muted); }
.live__value { font-family: var(--font-measured); font-size: var(--text-2xl); font-variant-numeric: tabular-nums slashed-zero; letter-spacing: -0.02em; line-height: 1.1; white-space: nowrap; }
#live-now { font-size: clamp(2rem, 1.4rem + 2.5vw, 3rem); color: var(--color-accent); }
#live-now .unit { color: var(--color-accent); opacity: 0.7; }
.live__chart { margin: 0; display: grid; gap: var(--space-xs); padding: var(--space-md); border: var(--rule-hair) solid var(--color-rule); border-radius: var(--radius-card); background: var(--color-paper-2); }
#live-canvas { display: block; width: 100%; height: clamp(260px, 48vh, 480px); cursor: crosshair; touch-action: pan-y; }
.note { max-width: 65ch; font-size: var(--text-sm); color: var(--color-muted); }
.meta { font-size: var(--text-sm); color: var(--color-muted); }
.measured { font-family: var(--font-measured); font-variant-numeric: tabular-nums slashed-zero; }

/* the reading and its facts: one surface cut by hairlines */
.panels { color: var(--color-ink); display: grid; grid-template-columns: minmax(0, 1.7fr) minmax(0, 1fr); gap: var(--rule-hair); background: var(--color-rule); border: var(--rule-hair) solid var(--color-rule); border-radius: var(--radius-card); overflow: hidden; }
.panels > * { background: var(--color-paper-2); color: var(--color-ink); }
.lead { display: grid; grid-template-rows: auto 1fr; gap: var(--space-lg); padding: var(--space-xl); }
.reading dt, .facts dt { font-size: var(--text-sm); font-weight: 500; color: var(--color-muted); }
#voltage { margin-top: var(--space-xs); font-family: var(--font-measured); font-size: var(--text-reading); font-weight: 400; font-variant-numeric: tabular-nums slashed-zero; letter-spacing: -0.04em; line-height: 1; color: var(--color-ink); white-space: nowrap; }
#measurement-age { margin-top: var(--space-sm); }
.state { margin-top: var(--space-xs); color: var(--color-ink-2); }
.state:empty { display: none; }
#low-warning { margin-top: var(--space-2xs); color: var(--color-bad); font-size: var(--text-sm); }
#low-warning:empty { display: none; }
.trace { display: grid; grid-template-rows: 1fr auto; gap: var(--space-xs); margin: 0; }
.trace__plot { position: relative; min-height: 160px; border-bottom: var(--rule-hair) solid var(--color-rule-2); }
.trace svg { position: absolute; inset: 0; display: block; width: 100%; height: 100%; }
.trace polyline { fill: none; stroke: var(--color-cool); stroke-width: 2; stroke-linejoin: round; stroke-linecap: round; }
.trace figcaption { font-size: var(--text-sm); color: var(--color-muted); }
/* reference voltages: the signature, shared with the live chart */
.ref { position: absolute; left: 0; right: 0; border-top: var(--rule-hair) dashed var(--color-rule-2); pointer-events: none; }
.ref span { position: absolute; right: 0; bottom: var(--space-2xs); font-family: var(--font-measured); font-size: var(--text-xs); color: var(--color-muted); }
.facts { display: grid; grid-auto-rows: 1fr; gap: var(--rule-hair); background: var(--color-rule); }
.facts > div { display: grid; align-content: start; gap: var(--space-2xs); padding: var(--space-lg); background: var(--color-paper-2); }
.fact { font-size: var(--text-lg); font-weight: 500; color: var(--color-ink); overflow-wrap: break-word; }
.fact.measured { font-size: var(--text-md); }

.message { min-height: 1lh; font-size: var(--text-sm); overflow-wrap: break-word; }
.message:empty { min-height: 0; }
.error { color: var(--color-bad); }
.success { color: var(--color-ok); }

/* the log: heading and download on the left, the table on the right */
.logs { display: grid; grid-template-columns: minmax(0, 1fr) minmax(0, 2fr); gap: var(--space-md) var(--gap-columns); align-items: start; }
.logs__head { display: grid; gap: var(--space-md); justify-items: start; }
.logs__head h2 { margin-bottom: var(--space-xs); }
.logs > * { min-width: 0; }
.logs__body { display: grid; grid-template-columns: minmax(0, 1fr); gap: var(--space-md); }
.downloads { display: flex; flex-wrap: wrap; gap: var(--space-xs); }
tbody tr { transition: background-color var(--dur-micro) var(--ease-out); }
@media (hover: hover) { tbody tr:hover { background: var(--color-paper-2); } }
.narrow-only { display: none; }
.log-scroll { border-block: var(--rule-hair) solid var(--color-rule); overflow-x: auto; }
table { width: 100%; border-collapse: collapse; }
th, td { padding: var(--space-xs) var(--space-md); text-align: left; border-bottom: var(--rule-hair) solid var(--color-rule); }
thead { position: sticky; top: 0; z-index: var(--z-sticky); }
th { background: var(--color-paper); font-size: var(--text-sm); font-weight: 500; color: var(--color-muted); white-space: nowrap; }
td { font-family: var(--font-measured); font-size: var(--text-sm); font-variant-numeric: tabular-nums slashed-zero; color: var(--color-ink-2); }
th:first-child, td:first-child { padding-left: 0; }
th:last-child, td:last-child { padding-right: 0; text-align: right; white-space: nowrap; }
tbody tr:last-child td { border-bottom: 0; }
#empty { padding: var(--space-lg) 0; color: var(--color-muted); }

/* settings */
h3 { margin: 0; font-size: var(--text-md); font-weight: 500; line-height: 1.3; }
.settings { columns: 2; column-gap: var(--gap-columns); }
.settings > .card { break-inside: avoid; margin-bottom: var(--gap-columns); }
.card { display: flex; flex-direction: column; gap: var(--space-md); padding: var(--space-lg); border: var(--rule-hair) solid var(--color-rule); border-radius: var(--radius-card); background: var(--color-paper-2); }
.card__figure { display: grid; gap: var(--space-2xs); }
.card__figure dd { font-family: var(--font-measured); font-size: var(--text-xl); font-variant-numeric: tabular-nums slashed-zero; color: var(--color-ink); }
.card__figure dt { font-size: var(--text-sm); color: var(--color-muted); }
.card p:not([class]) { color: var(--color-ink-2); }
.card .btn { align-self: flex-start; justify-self: start; }
.card__row { display: grid; gap: var(--space-xs); padding-top: var(--space-md); border-top: var(--rule-hair) solid var(--color-rule); }
.storage-meter { height: 6px; border-radius: 3px; background: var(--color-paper-3); overflow: hidden; }
.storage-meter span { display: block; height: 100%; width: 0; background: var(--color-cool); transition: width var(--dur-short) var(--ease-out); }
.settings__wide { grid-column: 1 / -1; }
.net { display: grid; margin: 0; }
.net > div { display: grid; grid-template-columns: minmax(0, 1fr) auto; gap: var(--space-2xs) var(--space-md); padding: var(--space-sm) 0; border-top: var(--rule-hair) solid var(--color-rule); }
.net > div:first-child { padding-top: 0; border-top: 0; }
.net dt { font-size: var(--text-sm); color: var(--color-muted); }
.net dd { margin: 0; }
.net__name { grid-column: 1; font-family: var(--font-measured); color: var(--color-ink); overflow-wrap: anywhere; }
.net__state { grid-column: 2; grid-row: 1 / span 2; align-self: center; font-size: var(--text-sm); font-weight: 500; color: var(--color-muted); white-space: nowrap; }
.net__detail { grid-column: 1 / -1; font-size: var(--text-sm); color: var(--color-muted); }
.net__detail:empty { display: none; }

/* forms */
.form { display: grid; gap: var(--space-sm); }
.form label { display: grid; grid-template-columns: minmax(0, 1fr) auto; align-items: center; gap: var(--space-md); font-size: var(--text-sm); color: var(--color-ink-2); }
.field { display: inline-flex; align-items: center; gap: var(--space-xs); color: var(--color-muted); font-size: var(--text-sm); }
.field span { min-width: 2em; }
.field input { width: 7rem; min-height: 40px; padding: 0 var(--space-sm); border: var(--rule-hair) solid var(--color-rule-2); border-radius: var(--radius-pill); background: var(--color-paper); color: var(--color-ink); font: inherit; font-family: var(--font-measured); font-variant-numeric: tabular-nums; text-align: right; }
.field select { min-height: 40px; padding: 0 var(--space-sm); border: var(--rule-hair) solid var(--color-rule-2); border-radius: var(--radius-pill); background: var(--color-paper); color: var(--color-ink); font: inherit; }
.field select:focus-visible, .field input:focus-visible { outline: 2px solid var(--color-focus); outline-offset: 1px; border-color: transparent; }
.form .btn { justify-self: start; margin-top: var(--space-xs); }
.form--inline { grid-template-columns: minmax(0, 1fr) auto; align-items: end; }
.form--inline .btn { margin-top: 0; }
.card__actions { display: flex; flex-wrap: wrap; gap: var(--space-xs); }
.field input[type="text"], .field input[type="password"] { width: min(13rem, 46vw); text-align: left; font-family: inherit; }
.form label.check, label.check { display: flex; align-items: center; gap: var(--space-xs); font-size: var(--text-sm); color: var(--color-ink-2); cursor: pointer; }
.check input { width: 18px; height: 18px; margin: 0; accent-color: var(--color-accent); }
#conn-warning:empty { display: none; }
.file { max-width: 100%; color: var(--color-ink-2); font-size: var(--text-sm); }
.file::file-selector-button { margin-right: var(--space-sm); min-height: 36px; padding: 0 var(--space-md); border: var(--rule-hair) solid var(--color-rule-2); border-radius: var(--radius-pill); background: var(--color-paper); color: var(--color-ink); font: inherit; cursor: pointer; }

/* health */
.health-cards { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: var(--gap-columns); align-items: stretch; }
.card__figure dd.figure-lg { font-size: var(--text-2xl); }
.good { color: var(--color-ok) !important; }
.caution { color: var(--color-accent) !important; }
.bad { color: var(--color-bad) !important; }
.chart-card { margin: 0; display: grid; gap: var(--space-xs); padding: var(--space-md); border: var(--rule-hair) solid var(--color-rule); border-radius: var(--radius-card); background: var(--color-paper-2); }
.chart-card canvas { display: block; width: 100%; height: 240px; }
#daily-canvas { height: 300px; }
.drive-stats { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: var(--space-md); margin: 0; }
.drive-stats > div { display: grid; gap: var(--space-2xs); align-content: space-between; }
.drive-stats dt { font-size: var(--text-sm); color: var(--color-muted); }
.drive-stats dd { margin: 0; font-family: var(--font-measured); font-size: var(--text-xl); font-variant-numeric: tabular-nums slashed-zero; color: var(--color-ink); }
.table-num th:not(:first-child), .table-num td:not(:first-child) { text-align: right; }
td.muted { color: var(--color-muted); font-family: var(--font-body); }
.card .table-num td, .card .table-num th { white-space: nowrap; }

/* controls */
.btn { position: relative; display: inline-flex; align-items: center; justify-content: center; min-height: 40px; padding: 0 var(--space-md); border: var(--rule-hair) solid var(--color-rule-2); border-radius: var(--radius-pill); background: var(--color-paper-2); color: var(--color-ink); font-size: var(--text-sm); font-weight: 500; line-height: 1; white-space: nowrap; text-decoration: none; cursor: pointer; transition: background-color var(--dur-short) var(--ease-out), border-color var(--dur-short) var(--ease-out), transform var(--dur-micro) var(--ease-out); }
.btn::before { content: ""; position: absolute; inset: calc(-1 * var(--space-3xs)) 0; }
.btn--primary { border-color: var(--color-accent); background: var(--color-accent); color: var(--color-accent-ink); }
@media (hover: hover) {
  .btn:hover { border-color: var(--color-muted); background: var(--color-paper); }
  .btn--primary:hover { border-color: var(--color-accent-hover); background: var(--color-accent-hover); }
}
.btn--danger { border-color: var(--color-bad-soft); color: var(--color-bad); }
@media (hover: hover) { .btn--danger:hover { border-color: var(--color-bad); background: var(--color-bad-soft); } }
.btn:active { transform: translateY(1px); }
.btn:focus-visible { outline: 2px solid var(--color-focus); outline-offset: 2px; }
.btn:disabled { opacity: 0.55; cursor: not-allowed; transform: none; }
.btn[aria-busy="true"] { cursor: progress; }

.foot { padding-block: var(--space-lg) var(--space-xl); border-top: var(--rule-hair) solid var(--color-rule); }
footer.container { padding-block: 0; }
.foot p { max-width: 65ch; font-size: var(--text-sm); color: var(--color-muted); }

@media (max-width: 60rem) {
  :root { --gutter: 24px; }
  .panels, .logs, .health-cards { grid-template-columns: minmax(0, 1fr); }
  .settings { columns: 1; }
  .facts { grid-auto-rows: auto; }
  .live__stats { grid-template-columns: repeat(2, minmax(0, 1fr)); }
}
@media (max-width: 40rem) {
  :root { --gutter: 16px; }
  .bar__in { grid-template-columns: minmax(0, 1fr) auto; grid-template-areas: "title status" "tabs tabs"; }
  .bar__in .tabs { justify-self: start; }
  main, .view { gap: var(--space-lg); }
  main { padding-block: var(--space-lg) var(--space-xl); }
  .live__stats > div { padding: var(--space-md); }
  .lead { padding: var(--space-lg); }
  .facts > div { padding: var(--space-md) var(--space-lg); }
  .downloads, .downloads .btn { width: 100%; }
  .card .btn, .form .btn { align-self: stretch; justify-self: stretch; }
  .form--inline { grid-template-columns: minmax(0, 1fr); }
  th, td { padding: var(--space-xs) var(--space-2xs); }
  th:first-child, td:first-child { padding-left: 0; }
  th:last-child, td:last-child { padding-right: 0; }
  .wide-only { display: none; }
  .drive-stats dd { font-size: var(--text-md); }
  .narrow-only { display: inline; }
  th { white-space: normal; vertical-align: bottom; }
  .chart-card { padding: var(--space-sm); }
}
@media (prefers-reduced-motion: reduce) {
  *, *::before, *::after { transition-duration: 0.01ms !important; }
}
</style>
</head>
<body>
<header class="bar">
<div class="container bar__in">
<div class="bar__title"><h1 id="car-title">Car battery monitor</h1><p id="car-sub" class="sub">On the CarBatteryMonitor Wi-Fi</p></div>
<nav class="tabs" aria-label="Views"><a class="tab" href="#overview" data-view="overview" aria-current="page">Overview</a><a class="tab" href="#health" data-view="health">Health</a><a class="tab" href="#live" data-view="live">Live</a><a class="tab" href="#settings" data-view="settings">Settings</a></nav>
<span id="connection" class="chip" role="status">Connecting</span>
</div>
</header>
<main id="main" class="container">
<div id="view-overview" class="view">
<p id="sleep-note" class="note">Wi-Fi is available only while the board is awake. It turns off during the 10-minute deep sleep, even if you are connected. This network has no internet.</p>
<section class="panels" aria-label="Current status">
<div class="lead">
<dl class="reading">
<dt>Last measured voltage</dt>
<dd id="voltage"><span>--</span><span class="unit">V</span></dd>
<dd id="measurement-age" class="meta">Waiting for a reading</dd>
<dd id="battery-state" class="state"></dd>
<dd id="low-warning" role="status"></dd>
</dl>
<figure class="trace">
<div class="trace__plot">
<svg viewBox="0 0 600 120" preserveAspectRatio="none" role="img" aria-label="Voltage chart of the recent logs, oldest on the left"><polyline id="trace-line" points="" vector-effect="non-scaling-stroke"/></svg>
<div id="trace-refs"></div>
</div>
<figcaption id="trace-caption">The chart appears once two readings are logged</figcaption>
</figure>
</div>
<dl class="facts">
<div><dt>Monitoring status</dt><dd id="phase" class="fact">Waiting for status</dd><dd class="meta"><span id="sleep">Sleep: --</span><br><span id="next-reading">Next check: --</span></dd></div>
<div><dt>Board clock, Europe/Tallinn</dt><dd id="clock" class="fact measured">--</dd><dd class="meta">EET / EEST, automatic daylight saving</dd></div>
<div><dt>Battery temperature</dt><dd id="temp" class="fact">--</dd><dd id="temp-note" class="meta">--</dd></div>
<div><dt>Storage and uptime</dt><dd id="storage" class="fact">--</dd><dd id="uptime" class="meta">--</dd></div>
</dl>
</section>
<p id="status-error" class="message error" role="status"></p>
<section class="logs" aria-labelledby="logs-title">
<div class="logs__head">
<div><h2 id="logs-title">Last 50 voltage logs</h2><p class="meta">Newest first, Tallinn time, refreshes every 10 s</p></div>
<div class="downloads">
<a class="btn" href="/voltages.csv" download="voltages.csv">Download full CSV</a>
</div>
</div>
<div class="logs__body">
<div class="log-scroll">
<table><thead><tr><th scope="col">Date and time</th><th scope="col">Voltage</th></tr></thead><tbody id="logs"></tbody></table>
<p id="empty">Loading logs…</p>
</div>
<p id="logs-error" class="message error" role="status"></p>
</div>
</section>
</div>
<section id="view-settings" class="view" aria-labelledby="settings-title" hidden>
<div><h2 id="settings-title">Settings</h2><p class="meta">Network, clock, monitoring, calibration and log storage for this board, applied immediately</p></div>
<div class="settings">
<section class="card" aria-labelledby="net-title">
<h3 id="net-title">Network</h3>
<dl class="net">
<div><dt>Board Wi-Fi</dt><dd id="net-ap-name" class="net__name">--</dd><dd id="net-ap-state" class="net__state">--</dd><dd id="net-ap-detail" class="net__detail"></dd></div>
<div><dt>Phone hotspot</dt><dd id="net-hotspot-name" class="net__name">--</dd><dd id="net-hotspot-state" class="net__state">--</dd><dd id="net-hotspot-detail" class="net__detail"></dd></div>
<div><dt>MQTT to Home Assistant</dt><dd id="net-mqtt-name" class="net__name">--</dd><dd id="net-mqtt-state" class="net__state">--</dd><dd id="net-mqtt-detail" class="net__detail"></dd></div>
</dl>
<p id="net-message" class="message" role="status"></p>
<p class="meta">The hotspot and MQTT connect only while the board is awake. Change names and passwords under Connections.</p>
</section>
<section class="card" aria-labelledby="fw-title">
<h3 id="fw-title">Firmware</h3>
<dl class="card__figure"><dt>Installed version</dt><dd id="fw-version">--</dd></dl>
<p id="fw-status">Loading</p>
<label class="check" for="fw-auto"><input id="fw-auto" type="checkbox"> Install new releases automatically</label>
<form id="fw-interval-form" class="form form--inline" novalidate>
<label for="fw-interval">Check for updates every<span class="field"><input id="fw-interval" name="interval_h" type="number" min="1" max="168" step="1" inputmode="numeric" required><span>h</span></span></label>
<button id="fw-interval-save" class="btn" type="submit">Save</button>
</form>
<div class="card__actions"><button id="fw-check" class="btn" type="button">Check for updates</button><button id="fw-install" class="btn btn--primary" type="button" hidden>Install</button></div>
<p id="fw-message" class="message" role="status"></p>
<div class="card__row">
<h3>Install from a file</h3>
<p>Upload firmware.bin from a release on GitHub, for example when the board has no internet.</p>
<form id="fw-upload-form" class="form" novalidate>
<input id="fw-file" class="file" type="file" accept=".bin,application/octet-stream" aria-label="Firmware file">
<button id="fw-upload" class="btn" type="submit">Upload and install</button>
</form>
<p id="fw-upload-message" class="message" role="status"></p>
</div>
<p id="fw-source" class="meta"></p>
</section>
<section class="card" aria-labelledby="conn-title">
<h3 id="conn-title">Connections</h3>
<p id="conn-warning" class="caution" role="status"></p>
<form id="conn-form" class="form" novalidate>
<label for="conn-car">Car name<span class="field"><input id="conn-car" name="car_name" type="text" maxlength="24" autocomplete="off" placeholder="not set"></span></label>
<label for="conn-ap">Board Wi-Fi password<span class="field"><input id="conn-ap" name="ap_password" type="password" minlength="8" maxlength="63" autocomplete="new-password" placeholder="unchanged"></span></label>
<label for="conn-ssid">Phone hotspot name<span class="field"><input id="conn-ssid" name="hotspot_ssid" type="text" maxlength="32" autocomplete="off" placeholder="off"></span></label>
<label for="conn-hpass">Hotspot password<span class="field"><input id="conn-hpass" name="hotspot_password" type="password" maxlength="63" autocomplete="new-password"></span></label>
<label for="conn-host">MQTT server<span class="field"><input id="conn-host" name="mqtt_host" type="text" maxlength="64" autocomplete="off" placeholder="off"></span></label>
<label for="conn-port">MQTT port<span class="field"><input id="conn-port" name="mqtt_port" type="number" min="1" max="65535" step="1" inputmode="numeric"></span></label>
<label class="check" for="conn-tls"><input id="conn-tls" name="mqtt_tls" type="checkbox"> Encrypted connection (TLS)</label>
<label for="conn-user">MQTT user<span class="field"><input id="conn-user" name="mqtt_user" type="text" maxlength="64" autocomplete="off"></span></label>
<label for="conn-mpass">MQTT password<span class="field"><input id="conn-mpass" name="mqtt_password" type="password" maxlength="64" autocomplete="new-password"></span></label>
<button id="conn-save" class="btn btn--primary" type="submit">Save and restart</button>
</form>
<p id="conn-message" class="message" role="status"></p>
<p class="meta">Passwords are never shown; leave a password empty to keep it. Saving restarts the board. The hotspot and MQTT are off while their name or server is empty.</p>
</section>
<section class="card" aria-labelledby="clock-title">
<h3 id="clock-title">Clock</h3>
<dl class="card__figure"><dt>Board time, Europe/Tallinn</dt><dd id="settings-clock">--</dd></dl>
<p>Copies this phone or computer’s time to the board. Check its clock first. The board keeps UTC and this page shows Tallinn time.</p>
<button id="set-clock" class="btn btn--primary" type="button">Set clock from this device</button>
<p id="clock-message" class="message" role="status"></p>
<p class="meta">After USB power loss, time resumes from the last saved checkpoint. Time elapsed since that checkpoint cannot be recovered without an external RTC.</p>
</section>
<section class="card" aria-labelledby="storage-title">
<h3 id="storage-title">Log storage</h3>
<dl class="card__figure"><dt id="storage-percent">Flash used</dt><dd id="storage-detail">--</dd></dl>
<div class="storage-meter" aria-hidden="true"><span id="storage-bar"></span></div>
<p class="meta">Logging never stops: at about a third of the flash the log moves to voltages.1.csv, replacing the older one, and a new file starts. Download full CSV includes both.</p>
<div class="card__row">
<h3>Clear log</h3>
<p>Deletes the voltage log, daily summaries and engine starts. Settings, the clock and calibration are kept.</p>
<button id="clear-logs" class="btn btn--danger" type="button">Clear log</button>
</div>
<div class="card__row">
<h3>Format flash</h3>
<p>Erases all log storage and sets it up again. Use it on first setup, or when the flash cannot be mounted. The clock is stored separately and is kept.</p>
<button id="format-flash" class="btn btn--danger" type="button">Format flash…</button>
</div>
<p id="storage-message" class="message" role="status"></p>
</section>
<section class="card" aria-labelledby="battery-title">
<h3 id="battery-title">Battery</h3>
<form id="battery-form" class="form" novalidate>
<label for="set-battery-type">Type<span class="field"><select id="set-battery-type" name="battery_type">
<option value="agm">AGM</option><option value="efb">EFB</option><option value="flooded">Standard (flooded)</option><option value="lifepo4">Lithium (LiFePO4)</option>
</select></span></label>
<label for="set-capacity">Capacity<span class="field"><input id="set-capacity" name="capacity_ah" type="number" min="2" max="250" step="1" inputmode="numeric" placeholder="unknown"><span>Ah</span></span></label>
<label for="set-fitted">Battery fitted<span class="field"><input id="set-fitted" name="battery_fitted" type="date" min="2000-01-01"></span></label>
<button id="battery-save" class="btn btn--primary" type="submit">Save battery</button>
<button id="crank-reset" class="btn" type="button">New battery fitted today</button>
</form>
<p id="battery-message" class="message" role="status"></p>
<p class="meta">Printed on the battery label, e.g. "AGM 105Ah". A label in Wh: divide by 12.8 for lithium (51.2 Wh is 4 Ah). The type sets the charge table, the normal charging range and the default warning and crank levels; the capacity turns the parked drain into an estimate in mA. The fitted date gives the battery's age, and cranking health counts only the starts since then.</p>
</section>
<section class="card" aria-labelledby="monitor-title">
<h3 id="monitor-title">Monitoring</h3>
<form id="settings-form" class="form" novalidate>
<label for="set-sleep">Sleep between checks<span class="field"><input id="set-sleep" name="sleep_min" type="number" min="1" max="60" step="1" inputmode="numeric" required><span>min</span></span></label>
<label for="set-awake">Awake time per check<span class="field"><input id="set-awake" name="awake_s" type="number" min="20" max="600" step="1" inputmode="numeric" required><span>s</span></span></label>
<label for="set-measure">Reading every<span class="field"><input id="set-measure" name="measure_s" type="number" min="5" max="60" step="1" inputmode="numeric" required><span>s</span></span></label>
<label for="set-warn">Low-voltage warning<span class="field"><input id="set-warn" name="low_warn_v" type="number" min="11" max="13.2" step="0.05" inputmode="decimal" required><span>V</span></span></label>
<label for="set-crank">Crank threshold<span class="field"><input id="set-crank" name="crank_v" type="number" min="8" max="12.5" step="0.1" inputmode="decimal" required><span>V</span></span></label>
<label for="set-weak">Weak crank alert below<span class="field"><input id="set-weak" name="weak_crank_v" type="number" min="6" max="11.5" step="0.1" inputmode="decimal" required><span>V</span></span></label>
<label class="check" for="set-deep-sleep"><input id="set-deep-sleep" name="deep_sleep" type="checkbox"> Deep sleep between checks</label>
<p id="deep-sleep-note" class="meta"></p>
<button id="settings-save" class="btn btn--primary" type="submit">Save settings</button>
</form>
<p id="settings-message" class="message" role="status"></p>
<p class="meta">Shorter sleep catches more engine starts but uses more power. An engine start is captured when the voltage dips below the crank threshold while the board is awake. A captured start that dips below the weak crank level raises an alert; a healthy big diesel can dip to about 9.5 V in the cold.</p>
</section>
<section class="card" aria-labelledby="cal-title">
<h3 id="cal-title">Calibration</h3>
<dl class="card__figure"><dt>Correction factor</dt><dd id="cal-factor">--</dd></dl>
<p>Measure the battery at its terminals with a multimeter and enter the reading. The board takes its own reading at the same moment and corrects itself.</p>
<form id="cal-form" class="form form--inline" novalidate>
<label for="cal-actual">Multimeter reading<span class="field"><input id="cal-actual" name="actual" type="number" min="5" max="20" step="0.01" inputmode="decimal" required><span>V</span></span></label>
<button id="cal-submit" class="btn" type="submit">Calibrate</button>
</form>
<div class="card__actions"><button id="cal-reset" class="btn" type="button">Reset to 1.0000</button></div>
<p id="cal-message" class="message" role="status"></p>
</section>
<section class="card" aria-labelledby="tcal-title">
<h3 id="tcal-title">Temperature calibration</h3>
<dl class="card__figure"><dt>Sensor correction</dt><dd id="tcal-offset">--</dd></dl>
<p id="tcal-note">Put a reference thermometer next to the BME680 for 15 minutes, out of the sun and away from the board, then enter its reading. The board corrects every later reading by the difference.</p>
<form id="tcal-form" class="form form--inline" novalidate>
<label for="tcal-actual">Thermometer reading<span class="field"><input id="tcal-actual" name="actual" type="number" min="-40" max="60" step="0.1" inputmode="decimal" required><span>°C</span></span></label>
<button id="tcal-submit" class="btn" type="submit">Calibrate</button>
</form>
<div class="card__actions"><button id="tcal-reset" class="btn" type="button">Reset to 0.0 °C</button></div>
<p id="tcal-message" class="message" role="status"></p>
</section>
</div>
</section>
<section id="view-health" class="view" aria-labelledby="health-title" hidden>
<div><h2 id="health-title">Battery health</h2><p class="meta">Worked out from the readings the board logs. Charge and drain need a rested battery; the charging check needs the engine running.</p></div>
<div class="health-cards">
<section class="card" aria-labelledby="soc-title">
<h3 id="soc-title">State of charge</h3>
<dl class="card__figure"><dt id="soc-label">From resting voltage</dt><dd id="soc-value" class="figure-lg">--</dd></dl>
<div class="storage-meter" aria-hidden="true"><span id="soc-bar"></span></div>
<p id="soc-note">Loading</p>
<p id="soc-meta" class="meta">Guide values for the chosen battery type at about 25 °C. Cold weather reads a little lower.</p>
</section>
<section class="card" aria-labelledby="drain-title">
<h3 id="drain-title">Drain while parked</h3>
<dl class="card__figure"><dt>Voltage lost per day</dt><dd id="drain-value" class="figure-lg">--</dd></dl>
<p id="drain-note">Loading</p>
<p id="drain-previous" class="meta"></p>
</section>
<section class="card" aria-labelledby="charge-title">
<h3 id="charge-title">Charging system</h3>
<dl class="card__figure"><dt id="charge-label">Engine running</dt><dd id="charge-value" class="figure-lg">--</dd></dl>
<p id="charge-note">Loading</p>
<p id="ripple-note" class="meta"></p>
</section>
<section class="card" aria-labelledby="soh-title">
<h3 id="soh-title">State of health</h3>
<dl class="card__figure"><dt>Compared with this battery when new</dt><dd id="soh-value" class="figure-lg">--</dd></dl>
<p id="soh-verdict">Loading</p>
<p id="soh-early" class="meta"></p>
<p id="soh-rest"></p>
<p id="soh-crank"></p>
<div class="log-scroll" id="soh-history-wrap" hidden>
<table class="table-num"><thead><tr><th scope="col">Month</th><th scope="col">Rest after charge</th><th scope="col">Parked drain</th></tr></thead><tbody id="soh-history"></tbody></table>
</div>
<p class="meta">Two signs of ageing, each 100% when new and 0% at the end of its life: the resting voltage 2 h after a drive of 20 min or more (end: 70% charge), and the depth of crank dips (end: 40% deeper than the first 20 starts). Health is the weaker of the two; the forecast follows its monthly trend, compared with the same month a year earlier once there is one. With a temperature sensor both are compared as at 25 °C, so winter looks less like ageing.</p>
</section>
<section class="card" aria-labelledby="crank-title">
<h3 id="crank-title">Cranking health</h3>
<dl class="card__figure"><dt>Recent starts against this battery's own</dt><dd id="crank-value" class="figure-lg">--</dd></dl>
<p id="crank-age"></p>
<p id="crank-note">Loading</p>
<p id="crank-trend"></p>
<p id="crank-temp" class="meta"></p>
<div class="log-scroll" id="crank-months-wrap" hidden>
<table class="table-num"><thead><tr><th scope="col">Month</th><th scope="col">Starts</th><th scope="col">Avg dip</th><th scope="col">Temp</th><th scope="col">Lowest</th><th scope="col">Score</th></tr></thead><tbody id="crank-months"></tbody></table>
</div>
<p class="meta">Each captured start is scored 0 to 100 against this battery's first 20: how deep and how long the voltage dipped and how fast it came back. Cold weather deepens dips; with a temperature sensor the board learns by how much and corrects for it, otherwise compare the same months year to year.</p>
</section>
</div>
<p id="health-error" class="message error" role="status"></p>
<section class="logs" aria-labelledby="starts-title">
<div class="logs__head">
<div><h2 id="starts-title">Engine starts</h2><p id="starts-meta" class="meta">Voltage before and during each crank, newest first</p></div>
<div class="downloads"><a class="btn" href="/starts.csv" download="starts.csv">Download starts CSV</a></div>
</div>
<div class="logs__body">
<figure class="chart-card">
<canvas id="starts-canvas" role="img" aria-label="Crank dips: each bar runs from the voltage before the start down to the lowest voltage while cranking"></canvas>
<figcaption id="starts-caption" class="meta">Each bar: voltage before the start down to the lowest while cranking · dashed: crank threshold and the weak crank alert level</figcaption>
</figure>
<div class="log-scroll">
<table class="table-num"><thead><tr><th scope="col">Date and time</th><th scope="col">Before<span class="narrow-only">&nbsp;V</span></th><th scope="col">Lowest<span class="narrow-only">&nbsp;V</span></th><th scope="col">Below<span class="wide-only"> threshold</span><span class="narrow-only">&nbsp;s</span></th><th scope="col">After<span class="wide-only"> 6 s</span><span class="narrow-only">&nbsp;V</span></th><th scope="col">Temp<span class="narrow-only">&nbsp;°C</span></th><th scope="col">Score</th></tr></thead><tbody id="starts"></tbody></table>
<p id="starts-empty" class="meta">Loading starts…</p>
</div>
<p id="starts-error" class="message error" role="status"></p>
</div>
</section>
<section class="logs" aria-labelledby="drives-title">
<div class="logs__head">
<div><h2 id="drives-title">Drives</h2><p id="drives-meta" class="meta">Each period with the engine running and the battery charging, newest first</p></div>
<div class="downloads"><a class="btn" href="/trips.csv" download="trips.csv">Download drives CSV</a></div>
</div>
<div class="logs__body">
<dl class="drive-stats">
<div><dt>Drives in the last 7 days</dt><dd id="drives-count">--</dd></div>
<div><dt>Time driven</dt><dd id="drives-time">--</dd></div>
<div><dt>Short drives</dt><dd id="drives-short">--</dd></div>
</dl>
<p id="drives-note" role="status"></p>
<div class="log-scroll">
<table class="table-num"><thead><tr><th scope="col">Start</th><th scope="col">Duration</th><th scope="col">Highest<span class="narrow-only">&nbsp;V</span></th><th scope="col">Average<span class="narrow-only">&nbsp;V</span></th><th scope="col">Before<span class="narrow-only">&nbsp;V</span></th></tr></thead><tbody id="drives"></tbody></table>
<p id="drives-empty" class="meta">Loading drives…</p>
</div>
<p id="drives-error" class="message error" role="status"></p>
</div>
</section>
<section class="logs" aria-labelledby="parked-title">
<div class="logs__head">
<div><h2 id="parked-title">After parking</h2><p class="meta">Hourly average voltage since the engine stopped. A car that goes to sleep levels off within a few hours; one that stays awake keeps falling.</p></div>
<div class="downloads"><a class="btn" href="/park.csv" download="park.csv">Download parked CSV</a></div>
</div>
<div class="logs__body">
<figure class="chart-card">
<canvas id="parked-canvas" role="img" aria-label="Hourly average voltage since the engine stopped"></canvas>
<figcaption id="parked-caption" class="meta">Starts after the next drive</figcaption>
</figure>
<p id="parked-note" role="status"></p>
<p id="parked-previous" class="meta"></p>
<div class="log-scroll" id="parks-wrap" hidden>
<table class="table-num"><thead><tr><th scope="col">Parked</th><th scope="col">For</th><th scope="col">Levelled off</th><th scope="col">Fall 3-8 h</th><th scope="col">Result</th></tr></thead><tbody id="parks"></tbody></table>
</div>
<p id="parks-error" class="message error" role="status"></p>
</div>
</section>
<section class="logs" aria-labelledby="daily-title">
<div class="logs__head">
<div><h2 id="daily-title">Last 90 days</h2><p class="meta">Lowest to highest reading per day, with the daily average; today so far included</p></div>
<div class="downloads"><a class="btn" href="/daily.csv" download="daily.csv">Download daily CSV</a></div>
</div>
<div class="logs__body">
<figure class="chart-card">
<canvas id="daily-canvas" role="img" aria-label="Daily voltage: band from the lowest to the highest reading of each day, line through the daily averages"></canvas>
<figcaption id="daily-caption" class="meta">Daily summaries appear after the first full day</figcaption>
</figure>
<p id="daily-error" class="message error" role="status"></p>
</div>
</section>
</section>
<section id="view-live" class="view" aria-labelledby="live-title" hidden>
<div class="live__head">
<div><h2 id="live-title">Live voltage</h2><p class="meta">Samples as fast as the board can and keeps the lowest and highest reading of every 5 ms, so cranking dips and short spikes stay visible. The board stays awake while this tab is open.</p></div>
<div class="live__controls">
<div class="seg" role="group" aria-label="Time window">
<button class="btn" type="button" data-window="5" aria-pressed="false">5 s</button>
<button class="btn" type="button" data-window="30" aria-pressed="true">30 s</button>
<button class="btn" type="button" data-window="120" aria-pressed="false">2 min</button>
<button class="btn" type="button" data-window="600" aria-pressed="false">10 min</button>
</div>
<div class="live__actions">
<button id="live-pause" class="btn" type="button">Pause</button>
<button id="live-reset" class="btn" type="button">Reset</button>
<button id="live-download" class="btn" type="button">Download CSV</button>
</div>
</div>
</div>
<dl class="live__stats">
<div><dt>Now</dt><dd id="live-now" class="live__value"><span>--</span><span class="unit">V</span></dd><dd class="meta">Average of the last 0.1 s</dd></div>
<div><dt>Lowest</dt><dd id="live-min" class="live__value"><span>--</span><span class="unit">V</span></dd><dd id="live-min-at" class="meta">Since reset</dd></div>
<div><dt>Highest</dt><dd id="live-max" class="live__value"><span>--</span><span class="unit">V</span></dd><dd id="live-max-at" class="meta">Since reset</dd></div>
<div><dt>Sample rate</dt><dd id="live-rate" class="live__value">--</dd><dd class="meta">ADC readings per second</dd></div>
</dl>
<figure class="live__chart">
<canvas id="live-canvas" role="img" aria-label="Live voltage chart: shaded band is the lowest to highest reading, line is the average, newest on the right"></canvas>
<figcaption id="live-readout" class="meta">Band: lowest to highest reading · line: average · dashed: 12.0 V flat, 12.6 V full, 14.4 V charging · hover or touch to read a point</figcaption>
</figure>
<p id="live-message" class="message" role="status"></p>
</section>
</main>
<footer class="container"><div class="foot"><p>Anyone with the Wi-Fi password can read logs, set the clock and erase storage. Nothing leaves this network.</p></div></footer>
<script>
const byId = id => document.getElementById(id);
const tallinn = new Intl.DateTimeFormat('sv-SE', {
  timeZone: 'Europe/Tallinn', year: 'numeric', month: '2-digit', day: '2-digit',
  hour: '2-digit', minute: '2-digit', second: '2-digit', hourCycle: 'h23'
});
const phases = {
  checking: 'Checking voltage', monitoring: 'Monitoring',
  waiting_voltage: 'No voltage detected (<=1 V)',
  waiting_clock: 'Clock needs to be set',
  waiting_filesystem: 'Flash not mounted; format it in Settings',
  error: 'Logging stopped; check serial error messages'
};
const sleepNotes = {
  on: sleep => `Wi-Fi is on only while the board is awake. It switches off during the ${sleep} deep sleep, even if you stay connected. This network has no internet.`,
  off: sleep => `Deep sleep is off (Settings), so Wi-Fi stays on. Between logging cycles the board idles for ${sleep} without taking readings. This network has no internet.`
};
let lastCsv = null;
// Lead-acid guide values, drawn as dashed lines on both charts.
let REFERENCES = [{v: 12.0, label: '12.0 V flat'}, {v: 12.6, label: '12.6 V full'}, {v: 14.4, label: '14.4 V charging'}];
const refText = () => REFERENCES.map(r => r.label).join(', ');
function setReferences(b) {
  if (!b || b.flat_v === undefined) return;
  const volts = v => `${v.toFixed(2).replace(/0$/, '')} V`;
  REFERENCES = [{v: b.flat_v, label: `${volts(b.flat_v)} flat`}, {v: b.full_v, label: `${volts(b.full_v)} full`}, {v: 14.4, label: '14.4 V charging'}];
  if (live.hoverX === null) byId('live-readout').textContent = `Band: lowest to highest reading · line: average · dashed: ${refText()} · hover or touch to read a point`;
}
function showVolts(id, volts) {
  byId(id).firstElementChild.textContent = volts === null ? '--' : volts.toFixed(2);
}
// 3725 -> "1 h 02 min 05 s", 75 -> "1 min 15 s", 9 -> "9 s"
function duration(totalSeconds) {
  const t = Math.max(0, Math.floor(totalSeconds));
  const d = Math.floor(t / 86400), h = Math.floor(t % 86400 / 3600);
  const m = Math.floor(t % 3600 / 60), s = t % 60;
  const pad = n => String(n).padStart(2, '0');
  if (d) return `${d} d ${h} h ${pad(m)} min`;
  if (h) return `${h} h ${pad(m)} min ${pad(s)} s`;
  if (m) return `${m} min ${pad(s)} s`;
  return `${s} s`;
}
function batteryStateText(battery) {
  if (!battery) return '';
  if (battery.state === 'charging') return 'Charging: engine running or a charger connected';
  if (battery.state === 'settling') return `Settling after charging; a resting reading in ${duration(battery.rest_remaining_s)}`;
  if (battery.state === 'rested' && battery.soc !== null) return `About ${battery.soc}% charged, from the resting voltage`;
  return '';
}
function parseCsv(text, header) {
  const lines = text.trim().split('\n');
  if (lines.shift() !== header) throw new Error('Invalid CSV header');
  return lines.filter(line => line.length > 0).map(line => line.trim().split(','));
}
const num = text => text === '' || text === undefined ? null : Number(text);
async function request(path, {timeout = 4000, ...options} = {}) {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), timeout);
  try {
    const response = await fetch(path, {...options, cache: 'no-store', signal: controller.signal});
    const text = await response.text();
    if (!response.ok) throw new Error(text || `HTTP ${response.status}`);
    return text;
  } finally {
    clearTimeout(timer);
  }
}
// ---- which car this board is in ----
const car = {name: null, slug: 'car', ap: 'CarBatteryMonitor'};
function carSlug(name) {
  const slug = name.normalize('NFD').replace(/[\u0300-\u036f]/g, '').toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-+/, '').slice(0, 20).replace(/-+$/, '');
  return slug || 'car';
}
function showCar(status) {
  if (status.car_name === undefined || (status.car_name === car.name && status.ap_name === car.ap)) return;
  car.name = status.car_name;
  car.slug = status.car_slug;
  car.ap = status.ap_name;
  byId('car-title').textContent = car.name || 'Car battery monitor';
  byId('car-sub').textContent = car.name ? `Battery monitor · ${car.ap} Wi-Fi` : `On the ${car.ap} Wi-Fi`;
  document.title = car.name ? `${car.name} · battery monitor` : 'Car battery monitor';
  // Downloads are named after the car, e.g. audi-sq7-voltages.csv.
  document.querySelectorAll('a[download]').forEach(link => {
    link.download = `${car.slug}-${link.getAttribute('href').slice(1)}`;
  });
}
async function refreshStatus() {
  try {
    const status = JSON.parse(await request('/api/status'));
    if (!Object.hasOwn(phases, status.state)) throw new Error('Invalid status received');
    showCar(status);
    setReferences(status.battery);
    byId('connection').textContent = 'Online';
    byId('connection').dataset.state = 'online';
    showVolts('voltage', status.voltage_v);
    byId('measurement-age').textContent = status.measurement_age_s === null
      ? 'Waiting for a reading' : `Measured ${duration(status.measurement_age_s)} ago`;
    byId('phase').textContent = phases[status.state];
    byId('clock').textContent = status.local_time === null ? 'Not set' : status.local_time;
    byId('settings-clock').textContent = status.local_time === null ? 'Not set' : status.local_time;
    byId('storage').textContent = !status.filesystem_ready ? 'Not mounted'
      : status.storage_total_bytes ? `Ready, ${Math.round(status.storage_used_bytes / status.storage_total_bytes * 100)}% used` : 'Ready';
    const kb = bytes => `${(bytes / 1024).toFixed(0)} KB`;
    if (status.storage_total_bytes) {
      const percent = status.storage_used_bytes / status.storage_total_bytes * 100;
      byId('storage-detail').textContent = `${kb(status.storage_used_bytes)} of ${kb(status.storage_total_bytes)}`;
      byId('storage-percent').textContent = `Flash used, ${percent.toFixed(0)}%`;
      byId('storage-bar').style.width = `${Math.min(100, percent)}%`;
    } else {
      byId('storage-detail').textContent = status.filesystem_ready ? 'Size unknown' : 'Not mounted';
      byId('storage-percent').textContent = status.filesystem_ready ? 'Flash used' : 'Format the flash to start logging';
      byId('storage-bar').style.width = '0';
    }
    byId('uptime').textContent = `Awake for ${duration(status.uptime_s)}`;
    const deepSleep = status.deep_sleep_enabled !== false;
    const sleepText = `${Math.round((status.sleep_s || 600) / 60)} min`;
    byId('sleep-note').textContent = deepSleep ? sleepNotes.on(sleepText) : sleepNotes.off(sleepText);
    byId('battery-state').textContent = batteryStateText(status.battery);
    const bt = status.battery || {};
    byId('temp').textContent = bt.temp_c === null || bt.temp_c === undefined ? '--' : `About ${bt.temp_c.toFixed(0)} °C`;
    byId('temp-note').textContent = bt.temp_sensor
      ? `Air ${bt.air_temp_c === null ? '--' : `${bt.air_temp_c.toFixed(1)} °C`}; the battery follows it over about 2 h`
      : 'No BME680 sensor found (SDA GPIO 6, SCL GPIO 7); readings are not temperature-corrected';
    byId('low-warning').textContent = status.alerts ? status.alerts.join(' · ')
      : status.battery && status.battery.low_warning
      ? `Below the ${status.battery.low_warn_v.toFixed(2)} V warning level. Charge the battery soon.` : '';
    const pause = deepSleep ? 'Sleep' : 'Idle';
    byId('sleep').textContent = status.live_active ? `${pause} held while Live is open`
      : status.sleep_in_s === null ? `${pause}: waiting for prerequisites` : `${pause} in ${duration(status.sleep_in_s)}`;
    byId('next-reading').textContent = status.state === 'error'
      ? 'Checks stopped' : `Next check in ${duration(status.next_check_in_s)}`;
    byId('status-error').textContent = status.logging_failed
      ? 'Monitoring has stopped because of an error. Existing logs can still be downloaded.' : '';
  } catch (error) {
    byId('connection').textContent = 'Offline';
    byId('connection').dataset.state = 'offline';
    byId('status-error').textContent = `Board unreachable or response invalid. It may be asleep; reconnect when Wi-Fi returns. ${error.message}`;
  }
}
function drawTrace(rows) {
  const line = byId('trace-line');
  const caption = byId('trace-caption');
  const points = rows.slice().reverse();
  if (points.length < 2) {
    line.setAttribute('points', '');
    byId('trace-refs').replaceChildren();
    caption.textContent = 'The chart appears once two readings are logged';
    return;
  }
  const values = points.map(row => row.voltage);
  const low = Math.min(...values);
  const high = Math.max(...values);
  const mid = (low + high) / 2;
  const half = Math.max((high - low) / 2 * 1.15, 0.2);
  const top = mid + half, span = half * 2;
  const y = v => 8 + (top - v) / span * 104; // viewBox units, 120 tall
  line.setAttribute('points', points.map((row, i) =>
    `${(i / (points.length - 1) * 600).toFixed(1)},${y(row.voltage).toFixed(1)}`).join(' '));
  byId('trace-refs').replaceChildren(...REFERENCES.filter(r => r.v > top - span && r.v < top).map(r => {
    const mark = document.createElement('div');
    const label = document.createElement('span');
    mark.className = 'ref';
    mark.style.top = `${(y(r.v) / 120 * 100).toFixed(2)}%`;
    label.textContent = r.label;
    mark.append(label);
    return mark;
  }));
  caption.textContent = `Last ${points.length} logs, oldest on the left · low ${low.toFixed(2)} V, high ${high.toFixed(2)} V`;
}
async function refreshLogs() {
  try {
    const csv = await request('/api/logs');
    if (csv === lastCsv) {
      byId('logs-error').textContent = '';
      return;
    }
    const lines = csv.trim().split('\n');
    const header = lines.shift();
    if (header !== 'timestamp_local,voltage_v')
      throw new Error('Invalid CSV header');
    const rows = lines.filter(line => line.length > 0).map(line => {
      const fields = line.trim().split(',');
      const date = new Date(fields[0]);
      const voltage = Number(fields[1]);
      if (fields.length !== 2 || fields[1] === '' || !Number.isFinite(date.getTime()) || !Number.isFinite(voltage))
        throw new Error('Invalid voltage log row');
      return {date, voltage};
    }).slice(-50).reverse();
    const scroll = document.querySelector('.log-scroll');
    const position = scroll.scrollTop;
    const fragment = document.createDocumentFragment();
    for (const row of rows) {
      const tr = document.createElement('tr');
      const dateCell = document.createElement('td');
      const voltageCell = document.createElement('td');
      dateCell.textContent = tallinn.format(row.date);
      voltageCell.textContent = `${row.voltage.toFixed(2)} V`;
      tr.append(dateCell, voltageCell);
      fragment.append(tr);
    }
    byId('logs').replaceChildren(fragment);
    byId('empty').hidden = rows.length > 0;
    byId('empty').textContent = 'No measurements recorded yet.';
    drawTrace(rows);
    scroll.scrollTop = position;
    lastCsv = csv;
    byId('logs-error').textContent = '';
  } catch (error) {
    byId('logs-error').className = 'message error';
    byId('logs-error').textContent = `Unable to load logs: ${error.message}`;
  }
}
byId('set-clock').addEventListener('click', async () => {
  const button = byId('set-clock');
  const message = byId('clock-message');
  button.disabled = true;
  button.setAttribute('aria-busy', 'true');
  message.className = 'message';
  message.textContent = 'Saving clock…';
  const epoch = Math.floor(Date.now() / 1000);
  try {
    await request('/api/clock', {
      method: 'POST',
      headers: {'Content-Type': 'application/x-www-form-urlencoded'},
      body: new URLSearchParams({epoch: String(epoch)})
    });
    message.className = 'message success';
    message.textContent = `Clock saved: ${tallinn.format(new Date(epoch * 1000))} Tallinn time`;
    await refreshStatus();
  } catch (error) {
    message.className = 'message error';
    message.textContent = `Clock was not confirmed saved: ${error.message}`;
  } finally {
    button.disabled = false;
    button.removeAttribute('aria-busy');
  }
});
byId('clear-logs').addEventListener('click', async () => {
  if (!confirm('Delete all logged readings in voltages.csv? Download it first if you need it. This cannot be undone.')) return;
  const button = byId('clear-logs');
  const message = byId('storage-message');
  button.disabled = true;
  button.setAttribute('aria-busy', 'true');
  message.className = 'message';
  message.textContent = 'Clearing log…';
  try {
    await request('/api/logs/clear', {
      method: 'POST',
      headers: {'Content-Type': 'application/x-www-form-urlencoded'},
      body: new URLSearchParams({confirm: 'ERASE'})
    });
    lastCsv = null;
    message.className = 'message success';
    message.textContent = 'Log cleared.';
    await refreshStatus();
  } catch (error) {
    message.className = 'message error';
    message.textContent = `Log was not cleared: ${error.message}`;
  } finally {
    button.disabled = false;
    button.removeAttribute('aria-busy');
  }
});
byId('format-flash').addEventListener('click', async () => {
  const typed = prompt('Format the flash? This erases ALL stored logs and cannot be undone. Download the CSV first if you need it.\n\nType FORMAT to confirm.');
  if (typed === null) return;
  const message = byId('storage-message');
  if (typed.trim().toUpperCase() !== 'FORMAT') {
    message.className = 'message error';
    message.textContent = 'Not formatted: the confirmation word did not match.';
    return;
  }
  const button = byId('format-flash');
  button.disabled = true;
  button.setAttribute('aria-busy', 'true');
  message.className = 'message';
  message.textContent = 'Formatting… this can take up to a minute. Keep this page open.';
  try {
    await request('/api/format', {
      method: 'POST',
      headers: {'Content-Type': 'application/x-www-form-urlencoded'},
      body: new URLSearchParams({confirm: 'FORMAT'}),
      timeout: 90000
    });
    lastCsv = null;
    message.className = 'message success';
    message.textContent = 'Flash formatted. All logs erased; logging resumes with the next reading.';
    await refreshStatus();
  } catch (error) {
    message.className = 'message error';
    message.textContent = `Format was not confirmed: ${error.message}`;
  } finally {
    button.disabled = false;
    button.removeAttribute('aria-busy');
  }
});
// ---- live view ----
const LIVE_CAP = 120000; // 10 minutes of 5 ms steps kept in the browser
const live = {
  min: new Uint16Array(LIVE_CAP), max: new Uint16Array(LIVE_CAP), avg: new Uint16Array(LIVE_CAP),
  flag: new Uint8Array(LIVE_CAP), // 0 = gap, 1 = reading, 3 = over-range reading
  total: 0, since: null, on: false, timer: 0, stepMs: 5, windowS: 30,
  paused: false, pausedEnd: 0, lowMv: null, lowAt: null, highMv: null, highAt: null,
  clipSeen: false, hoverX: null, frame: null
};
const chartColors = {band: 'rgba(111, 179, 240, 0.30)', line: '#79b8f2', grid: '#2c3138', ref: '#555c66',
  label: '#a3a9b2', clip: '#f07a6a', cross: '#f2b84b'};
const clockOnly = new Intl.DateTimeFormat('en-GB', {timeZone: 'Europe/Tallinn',
  hour: '2-digit', minute: '2-digit', second: '2-digit', hourCycle: 'h23'});
function livePush(mn, mx, av, clipped, at) {
  const i = live.total % LIVE_CAP;
  live.min[i] = mn; live.max[i] = mx; live.avg[i] = av; live.flag[i] = clipped ? 3 : 1;
  live.total++;
  if (live.lowMv === null || mn < live.lowMv) { live.lowMv = mn; live.lowAt = at; }
  if (live.highMv === null || mx > live.highMv) { live.highMv = mx; live.highAt = at; }
  if (clipped) live.clipSeen = true;
}
function liveGap(count) {
  for (let k = 0; k < Math.min(count, LIVE_CAP); k++) live.flag[(live.total + k) % LIVE_CAP] = 0;
  live.total += count;
}
function liveStats() {
  let sum = 0, n = 0;
  for (let k = 1; k <= 20 && k <= Math.min(live.total, LIVE_CAP); k++) {
    const i = (live.total - k) % LIVE_CAP;
    if (live.flag[i]) { sum += live.avg[i]; n++; }
  }
  showVolts('live-now', n ? sum / n / 1000 : null);
  showVolts('live-min', live.lowMv === null ? null : live.lowMv / 1000);
  showVolts('live-max', live.highMv === null ? null : live.highMv / 1000);
  byId('live-min-at').textContent = live.lowAt ? `At ${clockOnly.format(live.lowAt)}` : 'Since reset';
  byId('live-max-at').textContent = live.highAt ? `At ${clockOnly.format(live.highAt)}` : 'Since reset';
}
function liveMessage(text, kind = '') {
  byId('live-message').className = `message ${kind}`;
  byId('live-message').textContent = text;
}
function niceStep(range, target, steps) {
  return steps.find(s => s >= range / target) || steps[steps.length - 1];
}
function drawLive() {
  live.frame = null;
  const canvas = byId('live-canvas');
  const w = canvas.clientWidth, h = canvas.clientHeight;
  if (!w || !h) return;
  const dpr = window.devicePixelRatio || 1;
  if (canvas.width !== Math.round(w * dpr) || canvas.height !== Math.round(h * dpr)) {
    canvas.width = Math.round(w * dpr);
    canvas.height = Math.round(h * dpr);
  }
  const ctx = canvas.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, w, h);
  ctx.font = '12px ui-monospace, "Cascadia Mono", Consolas, monospace';
  const pad = {l: 60, r: 10, t: 10, b: 26};
  const pw = w - pad.l - pad.r, ph = h - pad.t - pad.b;
  if (pw < 20 || ph < 20) return;
  const span = live.windowS * 1000 / live.stepMs;
  const end = live.paused ? live.pausedEnd : live.total;
  const start = end - span;
  const oldest = Math.max(0, live.total - LIVE_CAP);
  const cols = Math.max(1, Math.floor(pw));
  const colW = pw / cols;
  const cmin = new Float32Array(cols), cmax = new Float32Array(cols), cavg = new Float32Array(cols);
  const cclip = new Uint8Array(cols), chas = new Uint8Array(cols);
  let lo = Infinity, hi = -Infinity;
  for (let c = 0; c < cols; c++) {
    const a = Math.floor(start + c * span / cols);
    const b = Math.max(a + 1, Math.floor(start + (c + 1) * span / cols));
    let mn = Infinity, mx = -Infinity, sum = 0, n = 0, clip = 0;
    for (let i = Math.max(a, oldest); i < Math.min(b, end); i++) {
      const k = i % LIVE_CAP;
      if (!live.flag[k]) continue;
      if (live.min[k] < mn) mn = live.min[k];
      if (live.max[k] > mx) mx = live.max[k];
      sum += live.avg[k]; n++;
      if (live.flag[k] & 2) clip = 1;
    }
    if (!n) continue;
    chas[c] = 1; cmin[c] = mn / 1000; cmax[c] = mx / 1000; cavg[c] = sum / n / 1000; cclip[c] = clip;
    if (cmin[c] < lo) lo = cmin[c];
    if (cmax[c] > hi) hi = cmax[c];
  }
  live.cols = {cmin, cmax, cavg, chas, cols, colW, pad, pw, ph, span, start, end};
  // y scale: fit the visible data, at least 0.5 V tall
  if (lo === Infinity) { lo = 11.5; hi = 13; }
  let range = hi - lo;
  if (range < 0.5) { const mid = (hi + lo) / 2; lo = mid - 0.25; hi = mid + 0.25; }
  else { lo -= range * 0.08; hi += range * 0.08; }
  const yStep = niceStep(hi - lo, 8, [0.05, 0.1, 0.2, 0.25, 0.5, 1, 2, 5, 10]);
  lo = Math.floor(lo / yStep) * yStep;
  hi = Math.ceil(hi / yStep) * yStep;
  const y = v => pad.t + (hi - v) / (hi - lo) * ph;
  ctx.lineWidth = 1;
  ctx.strokeStyle = chartColors.grid;
  ctx.fillStyle = chartColors.label;
  ctx.textAlign = 'right';
  ctx.textBaseline = 'middle';
  for (let v = lo; v <= hi + yStep / 2; v += yStep) {
    const yy = Math.round(y(v)) + 0.5;
    ctx.beginPath(); ctx.moveTo(pad.l, yy); ctx.lineTo(pad.l + pw, yy); ctx.stroke();
    ctx.fillText(`${v.toFixed(yStep < 0.1 ? 2 : 1)} V`, pad.l - 8, yy);
  }
  const xStep = niceStep(live.windowS, 6, [1, 2, 5, 10, 15, 30, 60, 120]);
  ctx.textAlign = 'center';
  ctx.textBaseline = 'top';
  for (let t = 0; t <= live.windowS; t += xStep) {
    const xx = Math.round(pad.l + pw - t / live.windowS * pw) + 0.5;
    ctx.beginPath(); ctx.moveTo(xx, pad.t); ctx.lineTo(xx, pad.t + ph); ctx.stroke();
    const label = t === 0 ? (live.paused ? 'paused' : 'now') : t >= 60 ? `-${t / 60} min` : `-${t} s`;
    ctx.textAlign = t === 0 ? 'right' : t >= live.windowS ? 'left' : 'center';
    ctx.fillText(label, xx, pad.t + ph + 8);
  }
  // reference voltages: dashed, labelled at the right edge
  ctx.save();
  ctx.setLineDash([3, 5]);
  ctx.strokeStyle = chartColors.ref;
  ctx.fillStyle = chartColors.label;
  ctx.textAlign = 'right';
  ctx.textBaseline = 'bottom';
  for (const r of REFERENCES) {
    if (r.v <= lo || r.v >= hi) continue;
    const yy = Math.round(y(r.v)) + 0.5;
    ctx.beginPath(); ctx.moveTo(pad.l, yy); ctx.lineTo(pad.l + pw, yy); ctx.stroke();
    ctx.fillText(r.label, pad.l + pw - 4, yy - 4);
  }
  ctx.restore();
  // min-max band, then the average line, then over-range marks
  ctx.fillStyle = chartColors.band;
  for (let c = 0; c < cols; c++) {
    if (!chas[c]) continue;
    const top = y(cmax[c]);
    ctx.fillRect(pad.l + c * colW, top, colW + 0.5, Math.max(1, y(cmin[c]) - top));
  }
  ctx.strokeStyle = chartColors.line;
  ctx.lineWidth = 1.5;
  ctx.lineJoin = 'round';
  ctx.beginPath();
  let penDown = false;
  for (let c = 0; c < cols; c++) {
    if (!chas[c]) { penDown = false; continue; }
    const xx = pad.l + (c + 0.5) * colW, yy = y(cavg[c]);
    if (penDown) ctx.lineTo(xx, yy); else ctx.moveTo(xx, yy);
    penDown = true;
  }
  ctx.stroke();
  ctx.fillStyle = chartColors.clip;
  for (let c = 0; c < cols; c++) if (cclip[c]) ctx.fillRect(pad.l + c * colW, pad.t, colW + 0.5, 4);
  if (live.hoverX !== null) {
    const c = Math.floor((live.hoverX - pad.l) / colW);
    if (c >= 0 && c < cols) {
      const xx = Math.round(pad.l + (c + 0.5) * colW) + 0.5;
      ctx.strokeStyle = chartColors.cross;
      ctx.lineWidth = 1;
      ctx.setLineDash([4, 4]);
      ctx.beginPath(); ctx.moveTo(xx, pad.t); ctx.lineTo(xx, pad.t + ph); ctx.stroke();
      ctx.setLineDash([]);
      const ago = (end - (start + (c + 0.5) * span / cols)) * live.stepMs / 1000;
      byId('live-readout').textContent = chas[c]
        ? `${ago.toFixed(2)} s ${live.paused ? 'before pause' : 'ago'}   low ${cmin[c].toFixed(2)} V   high ${cmax[c].toFixed(2)} V   avg ${cavg[c].toFixed(2)} V`
        : `${ago.toFixed(2)} s ago   no data`;
    }
  }
}
function scheduleDraw() {
  if (live.frame === null) live.frame = requestAnimationFrame(drawLive);
}
async function pollLive() {
  if (!live.on) return;
  let delay = 200;
  try {
    const data = JSON.parse(await request(live.since === null ? '/api/live' : `/api/live?since=${live.since}`));
    if (live.since !== null && data.from > live.since) {
      liveGap(data.from - live.since);
      liveMessage('Some readings were missed (slow connection); the chart shows a gap.', 'error');
    } else if (live.since !== null && data.from < live.since) {
      liveGap(1); // the board restarted
    } else {
      liveMessage(live.clipSeen ? 'Over range: the input went above about 27 V, so readings marked red are clipped.' : '', live.clipSeen ? 'error' : '');
    }
    const clipped = new Set(data.c);
    const now = Date.now();
    const count = data.b.length / 3;
    for (let j = 0; j < count; j++) {
      const at = new Date(now - (count - 1 - j) * live.stepMs);
      livePush(data.b[j * 3], data.b[j * 3 + 1], data.b[j * 3 + 2], clipped.has(j), at);
    }
    live.since = data.seq;
    live.stepMs = data.step_us / 1000;
    byId('live-rate').textContent = data.rate ? data.rate.toLocaleString('en-GB') : 'Starting';
    liveStats();
    if (!live.paused) scheduleDraw();
  } catch (error) {
    delay = 1000;
    liveMessage(`Board unreachable; retrying. It may be asleep: open this tab within the 60 s awake window. ${error.message}`, 'error');
  } finally {
    if (live.on) live.timer = setTimeout(pollLive, delay);
  }
}
function startLive() {
  if (live.on) return;
  live.on = true;
  if (live.since !== null) liveGap(1); // break the line where the view was closed
  live.since = null;
  scheduleDraw();
  pollLive();
}
function stopLive() {
  live.on = false;
  clearTimeout(live.timer);
}
document.querySelectorAll('[data-window]').forEach(button => button.addEventListener('click', () => {
  live.windowS = Number(button.dataset.window);
  document.querySelectorAll('[data-window]').forEach(b => b.setAttribute('aria-pressed', String(b === button)));
  scheduleDraw();
}));
byId('live-pause').addEventListener('click', () => {
  live.paused = !live.paused;
  live.pausedEnd = live.total;
  byId('live-pause').textContent = live.paused ? 'Resume' : 'Pause';
  scheduleDraw();
});
byId('live-reset').addEventListener('click', () => {
  live.flag.fill(0);
  live.total = 0;
  live.pausedEnd = 0;
  live.lowMv = live.highMv = live.lowAt = live.highAt = null;
  live.clipSeen = false;
  liveMessage('');
  liveStats();
  scheduleDraw();
});
byId('live-download').addEventListener('click', () => {
  const first = Math.max(0, live.total - LIVE_CAP);
  const rows = ['seconds,low_v,high_v,avg_v,over_range'];
  for (let i = first; i < live.total; i++) {
    const k = i % LIVE_CAP;
    if (!live.flag[k]) continue;
    rows.push(`${((i - first) * live.stepMs / 1000).toFixed(3)},${(live.min[k] / 1000).toFixed(3)},${(live.max[k] / 1000).toFixed(3)},${(live.avg[k] / 1000).toFixed(3)},${live.flag[k] & 2 ? 1 : 0}`);
  }
  const link = document.createElement('a');
  link.href = URL.createObjectURL(new Blob([rows.join('\n') + '\n'], {type: 'text/csv'}));
  link.download = `${car.slug}-live-voltage.csv`;
  link.click();
  setTimeout(() => URL.revokeObjectURL(link.href), 1000);
});
const liveCanvas = byId('live-canvas');
liveCanvas.addEventListener('pointermove', event => {
  live.hoverX = event.clientX - liveCanvas.getBoundingClientRect().left;
  scheduleDraw();
});
liveCanvas.addEventListener('pointerleave', () => {
  live.hoverX = null;
  byId('live-readout').textContent = `Band: lowest to highest reading · line: average · dashed: ${refText()} · hover or touch to read a point`;
  scheduleDraw();
});
window.addEventListener('resize', scheduleDraw);

// ---- shared chart frame for the Health charts ----
function setupCanvas(canvas) {
  const w = canvas.clientWidth, h = canvas.clientHeight;
  if (!w || !h) return null;
  const dpr = window.devicePixelRatio || 1;
  if (canvas.width !== Math.round(w * dpr) || canvas.height !== Math.round(h * dpr)) {
    canvas.width = Math.round(w * dpr);
    canvas.height = Math.round(h * dpr);
  }
  const ctx = canvas.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, w, h);
  ctx.font = '12px ui-monospace, "Cascadia Mono", Consolas, monospace';
  return {ctx, w, h};
}
// Grid, voltage labels and dashed guide lines; returns the plot geometry.
function chartFrame(c, lo, hi, guides) {
  const pad = {l: 60, r: 10, t: 10, b: 26};
  const pw = c.w - pad.l - pad.r, ph = c.h - pad.t - pad.b;
  if (hi - lo < 0.5) { const mid = (hi + lo) / 2; lo = mid - 0.25; hi = mid + 0.25; }
  else { const r = hi - lo; lo -= r * 0.08; hi += r * 0.08; }
  const step = niceStep(hi - lo, 6, [0.05, 0.1, 0.2, 0.25, 0.5, 1, 2, 5]);
  lo = Math.floor(lo / step) * step;
  hi = Math.ceil(hi / step) * step;
  const y = v => pad.t + (hi - v) / (hi - lo) * ph;
  const ctx = c.ctx;
  ctx.lineWidth = 1;
  ctx.strokeStyle = chartColors.grid;
  ctx.fillStyle = chartColors.label;
  ctx.textAlign = 'right';
  ctx.textBaseline = 'middle';
  for (let v = lo; v <= hi + step / 2; v += step) {
    const yy = Math.round(y(v)) + 0.5;
    ctx.beginPath(); ctx.moveTo(pad.l, yy); ctx.lineTo(pad.l + pw, yy); ctx.stroke();
    ctx.fillText(`${v.toFixed(step < 0.1 ? 2 : 1)} V`, pad.l - 8, yy);
  }
  ctx.save();
  ctx.setLineDash([3, 5]);
  ctx.strokeStyle = chartColors.ref;
  ctx.textBaseline = 'bottom';
  for (const g of guides) {
    if (g.v <= lo || g.v >= hi) continue;
    const yy = Math.round(y(g.v)) + 0.5;
    ctx.beginPath(); ctx.moveTo(pad.l, yy); ctx.lineTo(pad.l + pw, yy); ctx.stroke();
    ctx.fillText(g.label, pad.l + pw - 4, yy - 4);
  }
  ctx.restore();
  return {pad, pw, ph, y};
}
function emptyChart(c, text) {
  c.ctx.fillStyle = chartColors.label;
  c.ctx.textAlign = 'center';
  c.ctx.textBaseline = 'middle';
  c.ctx.font = '14px system-ui, sans-serif';
  c.ctx.fillText(text, c.w / 2, c.h / 2);
}

// ---- health ----
const healthData = {health: null, starts: [], daily: [], parks: []};
function setText(id, text, tone = '') {
  const el = byId(id);
  el.textContent = text;
  el.classList.remove('good', 'caution', 'bad');
  if (tone) el.classList.add(tone);
}
function renderHealth() {
  const h = healthData.health;
  if (!h) return;
  const b = h.battery;
  // state of charge
  if (b.state === 'rested' && b.soc !== null) {
    setText('soc-value', `${b.soc}%`, b.soc < 50 ? 'bad' : b.soc < 75 ? 'caution' : 'good');
    byId('soc-bar').style.width = `${b.soc}%`;
    const toFull = b.ah_to_full ? ` About ${b.ah_to_full} Ah short of full.` : '';
    setText('soc-note', (b.low_warning ? `Below the ${b.low_warn_v.toFixed(2)} V warning level. Charge the battery soon.` : 'Resting voltage, engine off for at least 2 h.') + toFull, b.low_warning ? 'bad' : '');
  } else {
    setText('soc-value', '--');
    byId('soc-bar').style.width = '0';
    setText('soc-note', b.state === 'charging' ? 'Engine running or charger on. Check again 2 h after it stops.'
      : b.state === 'settling' ? `Surface charge is settling; a reliable reading in ${duration(b.rest_remaining_s)}.`
      : 'Waiting for a reading');
  }
  byId('soc-meta').textContent = b.type === 'lifepo4'
    ? `Rough guide for a lithium (LiFePO4) battery${b.capacity_ah ? ` of ${b.capacity_ah} Ah` : ''}: its voltage hardly changes between about 20 and 90% charge, so trust the low end most.`
    : `Guide values for ${b.type === 'flooded' ? 'a standard flooded' : `an ${b.type_label}`} battery${b.capacity_ah ? ` of ${b.capacity_ah} Ah` : ''} at 25 °C. ${b.temp_c !== null && b.temp_c !== undefined ? `The voltage is corrected from the battery's estimated ${b.temp_c.toFixed(0)} °C.` : 'Cold weather reads a little lower; a temperature sensor corrects this.'}`;
  // drain
  const d = h.drain;
  if (d.v_per_day !== null) {
    const mv = Math.round(d.v_per_day * 1000);
    setText('drain-value', `${mv} mV/day`, d.elevated ? 'bad' : '');
    const notes = [];
    if (d.elevated) notes.push('Faster than the previous parked period. Something may be left on, or a module is not sleeping.');
    if (d.ma !== null && d.ma !== undefined) {
      notes.push(`Roughly ${d.ma} mA drawn while parked${d.ma > 100 ? ', more than the 20 to 50 mA of a car whose modules have gone to sleep' : ''}.`);
    } else if (b.type === 'lifepo4') notes.push('Lithium voltage hardly falls until the battery is nearly empty, so this is not turned into mA or days left; watch for a sudden drop instead.');
    else if (!b.capacity_ah) notes.push('Set the battery capacity in Settings to see this in mA.');
    if (d.days_to_warning !== null) notes.push(`About ${Math.round(d.days_to_warning)} days until the ${b.low_warn_v.toFixed(2)} V warning level at this rate.`);
    else if (mv <= 2) notes.push('No measurable drain.');
    notes.push(`Fitted over ${d.hours} h of rested readings.`);
    setText('drain-note', notes.join(' '), d.elevated ? 'bad' : '');
  } else {
    setText('drain-value', d.collecting ? 'Collecting' : '--');
    setText('drain-note', d.collecting
      ? `${d.hours} h of the 6 h of rested readings needed so far.`
      : 'Starts once the car has stood for 2 h after a drive.');
  }
  byId('drain-previous').textContent = d.previous_v_per_day !== null
    ? `Previous parked period: ${Math.round(d.previous_v_per_day * 1000)} mV/day` : '';
  // charging system
  const c = h.charging;
  if (c.verdict) {
    const tone = c.verdict === 'ok' ? 'good' : 'bad';
    setText('charge-value', `${c.voltage_v.toFixed(2)} V`, tone);
    const peak = c.peak_v !== null && c.peak_v !== undefined
      ? `Highest ${c.now ? 'this' : 'on that'} drive ${c.peak_v.toFixed(2)} V. ` : '';
    byId('charge-label').textContent = c.now ? 'Engine running now'
      : c.since_s !== null ? `Last drive, ${duration(c.since_s)} ago` : 'Last drive';
    setText('charge-note', peak + {
      ok: `Normal charging voltage (highest reading ${c.low_v.toFixed(2)} to ${c.high_v.toFixed(2)} V${b.temp_c !== null && b.temp_c !== undefined && b.type !== 'lifepo4' ? ` at ${b.temp_c.toFixed(0)} °C` : '; cold weather raises it'}).`,
      low: `Low. The charging system never reached ${c.low_v.toFixed(2)} V; it may not be charging fully.`,
      high: `High. Above ${c.high_v.toFixed(2)} V a regulator fault can overcharge and damage the battery.`
    }[c.verdict], c.verdict === 'ok' ? '' : 'bad');
  } else {
    setText('charge-value', '--');
    byId('charge-label').textContent = 'Engine running';
    setText('charge-note', 'No drive recorded yet. Checked while the board is awake with the engine running.');
  }
  if (c.ripple_v !== null && c.noise_v !== null) {
    const excess = Math.max(0, c.ripple_v - c.noise_v);
    setText('ripple-note', `Ripple ${excess.toFixed(2)} V above the board's noise floor (experimental)${excess > 0.5 ? '. High ripple can mean a failing alternator diode.' : ''}`, excess > 0.5 ? 'caution' : '');
  } else {
    setText('ripple-note', 'Ripple is measured on the next drive, against the noise floor taken at rest (experimental).');
  }
  // drives
  const dr = h.drives;
  byId('drives-count').textContent = dr.week.count;
  byId('drives-time').textContent = minutesText(dr.week.minutes);
  setText('drives-short', `${dr.week.short}`, dr.mostly_short ? 'caution' : '');
  setText('drives-note', dr.driving_now ? `Driving now, ${minutesText(dr.current_min)} so far.`
    : dr.mostly_short ? `Mostly short drives this week and none of 30 min or more. Drives under ${dr.short_min} min barely put back what the start took, so the battery is probably not getting fully recharged. A longer drive or a charger will help.`
    : dr.week.count ? `Short means under ${dr.short_min} min. The longest this week was ${minutesText(dr.week.longest_min)}.`
    : 'No drives in the last 7 days.', dr.mostly_short ? 'caution' : '');
  // after parking
  const p = h.parked;
  const prev = p.previous;
  if (dr.driving_now) {
    setText('parked-note', 'Driving now. The check starts when the engine stops.');
  } else if (p.verdict === 'awake') {
    setText('parked-note', `Fell ${p.early_mv_h.toFixed(1)} mV/h 3 to 8 h after parking, above the ${p.awake_mv_h} mV/h a sleeping car shows. Something may have kept the car awake: a light, an accessory or a module that did not go to sleep. Cold nights also lower the voltage, so check the next parked period too.`, 'bad');
  } else if (p.verdict === 'ok') {
    setText('parked-note', `The car went to sleep normally${p.settled_h !== null ? `: the voltage levelled off about ${p.settled_h} h after parking` : ''}. It fell ${Math.max(0, p.early_mv_h).toFixed(1)} mV/h 3 to 8 h after parking.`, 'good');
  } else if (p.since_s !== null && p.early_mv_h !== null && p.early_mv_h > p.awake_mv_h) {
    setText('parked-note', `Fell ${p.early_mv_h.toFixed(1)} mV/h 3 to 8 h after parking. That is normal after a long drive if the voltage now levels off; the result is ready about 15 h after parking.`);
  } else if (p.since_s !== null) {
    setText('parked-note', `Parked for ${duration(p.since_s)}. The check needs about 9 h of readings after parking.`);
  } else {
    setText('parked-note', 'Starts after the next drive.');
  }
  byId('parked-previous').textContent = prev.early_mv_h !== null
    ? `Previous parked period: ${Math.max(0, prev.early_mv_h).toFixed(1)} mV/h 3 to 8 h after parking${prev.settled_h !== null ? `, levelled off after about ${prev.settled_h} h` : ''}.` : '';
  drawStarts();
  drawDaily();
  drawParked();
}
function minutesText(minutes) {
  if (minutes === null || minutes === undefined) return '--';
  return minutes < 60 ? `${minutes} min` : `${Math.floor(minutes / 60)} h ${String(minutes % 60).padStart(2, '0')} min`;
}
function drawParked() {
  const c = setupCanvas(byId('parked-canvas'));
  if (!c) return;
  const p = healthData.health && healthData.health.parked;
  const points = p ? p.hours.map((v, h) => ({h, v})).filter(pt => pt.v !== null) : [];
  // the last 3 logged parked periods, first 24 h, drawn faintly behind the current one
  const earlier = healthData.parks.slice(-3).map(pk => pk.hourly.map((v, h) => ({h, v})).filter(pt => pt.v !== null)).filter(l => l.length >= 2);
  if (points.length < 2 && !earlier.length) { emptyChart(c, p && p.since_s !== null ? 'The first hours after parking appear here' : 'Starts after the next drive'); return; }
  const span = Math.max(12, p ? p.hours.length : 0, ...earlier.map(l => l[l.length - 1].h + 1));
  const all = [...points, ...earlier.flat()].map(pt => pt.v);
  const f = chartFrame(c, Math.min(...all), Math.max(...all), []);
  const x = h => f.pad.l + (h + 0.5) / span * f.pw;
  const ctx = c.ctx;
  // the 3 to 8 h window the check uses
  ctx.fillStyle = 'rgba(111, 179, 240, 0.08)';
  ctx.fillRect(f.pad.l + 3 / span * f.pw, f.pad.t, 6 / span * f.pw, f.ph);
  ctx.lineWidth = 1;
  ctx.strokeStyle = chartColors.ref;
  for (const line of earlier) {
    ctx.beginPath();
    line.forEach((pt, i) => { if (i) ctx.lineTo(x(pt.h), f.y(pt.v)); else ctx.moveTo(x(pt.h), f.y(pt.v)); });
    ctx.stroke();
  }
  ctx.strokeStyle = chartColors.line;
  ctx.lineWidth = 1.5;
  ctx.beginPath();
  points.forEach((pt, i) => { if (i) ctx.lineTo(x(pt.h), f.y(pt.v)); else ctx.moveTo(x(pt.h), f.y(pt.v)); });
  ctx.stroke();
  ctx.fillStyle = chartColors.line;
  points.forEach(pt => { ctx.beginPath(); ctx.arc(x(pt.h), f.y(pt.v), 2.5, 0, Math.PI * 2); ctx.fill(); });
  if (p && points.length >= 2 && p.settled_h !== null) {
    ctx.strokeStyle = chartColors.cross;
    ctx.setLineDash([3, 3]);
    ctx.beginPath();
    ctx.moveTo(x(p.settled_h), f.pad.t);
    ctx.lineTo(x(p.settled_h), f.pad.t + f.ph);
    ctx.stroke();
    ctx.setLineDash([]);
  }
  ctx.fillStyle = chartColors.label;
  ctx.textBaseline = 'top';
  ctx.textAlign = 'center';
  const every = span > 24 ? 6 : span > 12 ? 3 : 2;
  for (let h = 0; h <= span; h += every) ctx.fillText(`${h} h`, Math.min(Math.max(f.pad.l + h / span * f.pw, f.pad.l + 12), f.pad.l + f.pw - 12), f.pad.t + f.ph + 8);
  byId('parked-caption').textContent = `Hourly averages since parking${p && p.since_s !== null ? ` ${duration(p.since_s)} ago` : ''} · shaded: 3 to 8 h, used for the check${p && p.settled_h !== null ? ' · dashed: voltage levelled off' : ''}${earlier.length ? ` · grey: the last ${earlier.length === 1 ? 'parked period' : `${earlier.length} parked periods`}` : ''}`;
}
// Same formula as crankScore() in main.cpp: 0-100, or null while the reference is being learned.
function crankScore(st, k) {
  if (!k || k.ref_starts < k.ref_min || st.before === null || st.min === null) return null;
  const clamp = (x, max) => Math.min(max, Math.max(0, x));
  // dips compared at 25 °C once this battery's temperature slope is known
  const adjust = k.temp_slope_v_c !== null && k.temp_slope_v_c !== undefined && st.temp !== null && st.temp !== undefined;
  const refDrop = Math.max(0.3, adjust ? k.ref_drop_25_v : k.ref_drop_v), refBelow = Math.max(200, k.ref_below_ms);
  const drop = st.before - st.min - (adjust ? k.temp_slope_v_c * (st.temp - 25) : 0);
  let score = 100;
  score -= clamp((drop - refDrop) / refDrop * 100, 40);
  score -= clamp(((st.below ?? 0) - refBelow) / refBelow * 10, 20);
  if (st.after !== null && st.after < k.charging_v) score -= clamp((st.before - st.after - 0.1) * 50, 20);
  if (st.min < k.weak_v) score = Math.min(score, 35);
  return Math.round(Math.max(0, score));
}
const weakCrankV = () => healthData.health && healthData.health.crank ? healthData.health.crank.weak_v : 8.8;
const CRANK_GRADES = {good: ['Good', 'good'], weak: ['Weak', 'caution'], replace: ['Replace soon', 'bad']};
function renderCrank(k) {
  if (!k) return;
  const b = healthData.health.battery || {};
  if (b.fitted) {
    const years = b.age_days / 365.25;
    const age = b.age_days === null ? '' : years < 1 ? ` · ${Math.round(b.age_days / 30.4)} months old` : ` · ${years.toFixed(1)} years old`;
    const [lo, hi] = b.life_years;
    const fitted = new Intl.DateTimeFormat('en-GB', {day: 'numeric', month: 'short', year: 'numeric'}).format(new Date(`${b.fitted}T12:00`));
    let note = `Fitted ${fitted}${age}. ${b.type === 'flooded' ? 'Standard batteries' : `${b.type_label} batteries`} usually last ${lo} to ${hi} years.`;
    let tone = '';
    if (b.age_days !== null && years >= lo && (k.grade === 'weak' || k.grade === 'replace')) {
      note += ' Old and cranking weakly: plan a replacement before winter.';
      tone = 'bad';
    } else if (b.age_days !== null && years >= hi) {
      note += ' Past its usual life: watch the cranking score.';
      tone = 'caution';
    }
    setText('crank-age', note, tone);
  } else {
    setText('crank-age', 'Set the date the battery was fitted in Settings → Battery to see its age.');
  }
  const monthName = ym => new Intl.DateTimeFormat('en-GB', {month: 'short', year: 'numeric'}).format(new Date(`${ym}-15`));
  if (k.grade) {
    const [label, tone] = CRANK_GRADES[k.grade];
    setText('crank-value', `${label} · ${k.score}`, tone);
    setText('crank-note', `Median of the last 5 scored starts. Reference: a ${k.ref_drop_v.toFixed(2)} V dip${k.ref_drop_25_v !== null && k.ref_drop_25_v !== undefined ? ` (${k.ref_drop_25_v.toFixed(2)} V at 25 °C)` : ''} for ${(k.ref_below_ms / 1000).toFixed(1)} s${k.ref_starts < k.ref_size ? `, still learning (${k.ref_starts} of ${k.ref_size} starts)` : ''}.`,
      k.grade === 'replace' ? 'bad' : '');
  } else {
    setText('crank-value', 'Learning');
    setText('crank-note', `Scores start after ${k.ref_min} captured starts; ${k.ref_starts} so far.`);
  }
  const slope = k.temp_slope_v_c;
  setText('crank-temp', slope !== null && slope !== undefined
    ? `Corrected for temperature: this battery's dips deepen about ${(-slope * 10).toFixed(2)} V for every 10 °C colder, learned from ${k.temp_starts} starts. Scores and trends compare dips as at 25 °C.`
    : k.temp_starts ? `Temperature correction starts after 10 starts with a battery temperature spanning 10 °C; ${k.temp_starts} so far, spanning ${k.temp_span_c} °C.` : '');
  const adjusted = slope !== null && slope !== undefined;
  const months = k.months.filter(m => m.starts >= 3 && (!adjusted || m.avg_drop_25_v !== null));
  let trend = '';
  if (months.length >= 2) {
    const first = months[0], last = months[months.length - 1];
    const dip = m => adjusted ? m.avg_drop_25_v : m.avg_drop_v;
    const diff = dip(last) - dip(first);
    trend = Math.abs(diff) < 0.15 ? `Dips are about as deep as in ${monthName(first.month)}${adjusted ? ' at the same temperature' : ''}.`
      : `Dips are ${Math.abs(diff).toFixed(2)} V ${diff > 0 ? 'deeper' : 'shallower'} than in ${monthName(first.month)}${adjusted ? ' at the same temperature' : ''}${diff > 0 ? (adjusted ? '. The battery is ageing.' : '. If the weather was similar, the battery is ageing.') : '.'}`;
    setText('crank-trend', trend, diff >= 0.3 ? 'caution' : '');
  } else {
    setText('crank-trend', 'A trend appears once two months have at least 3 captured starts each.');
  }
  const body = document.createDocumentFragment();
  for (const m of k.months.slice().reverse()) {
    const tr = document.createElement('tr');
    for (const text of [monthName(m.month), m.starts, `${m.avg_drop_v.toFixed(2)} V`, m.avg_temp_c === null || m.avg_temp_c === undefined ? '--' : `${m.avg_temp_c.toFixed(0)} °C`, `${m.min_v.toFixed(2)} V`, m.avg_score ?? '--']) {
      const td = document.createElement('td');
      td.textContent = text;
      tr.append(td);
    }
    body.append(tr);
  }
  byId('crank-months').replaceChildren(body);
  byId('crank-months-wrap').hidden = !k.months.length;
}
function renderStartsTable() {
  const fragment = document.createDocumentFragment();
  for (const start of healthData.starts.slice().reverse().slice(0, 20)) {
    const tr = document.createElement('tr');
    // [text, unit]: on narrow screens the unit moves to the column header
    const cells = [[tallinn.format(start.date), ''],
      start.before === null ? ['--', ''] : [start.before.toFixed(2), 'V'],
      start.min === null ? ['not captured', ''] : [start.min.toFixed(2), 'V'],
      start.below === null ? ['--', ''] : [(start.below / 1000).toFixed(2), 's'],
      start.after === null ? ['--', ''] : [start.after.toFixed(2), 'V'],
      start.temp === null ? ['--', ''] : [start.temp.toFixed(0), '°C'],
      [crankScore(start, healthData.health && healthData.health.crank) ?? '--', '']];
    cells.forEach(([text, unit], i) => {
      const td = document.createElement('td');
      td.textContent = text;
      if (unit) {
        const span = document.createElement('span');
        span.className = 'wide-only';
        span.textContent = `\u00a0${unit}`;
        td.append(span);
      }
      if (i === 2 && start.min === null) td.className = 'muted';
      if (i === 2 && start.min !== null && start.min < weakCrankV()) td.className = 'bad';
      if (i === 6 && typeof text === 'number') td.className = text >= 70 ? '' : text >= 40 ? 'caution' : 'bad';
      tr.append(td);
    });
    fragment.append(tr);
  }
  byId('starts').replaceChildren(fragment);
}
const SOH_VERDICTS = {
  soon: ['Likely needs replacing within about 6 months.', 'bad'],
  year: ['Likely needs replacing within about a year.', 'caution'],
  ok: ['No replacement expected within a year.', 'good'],
  collecting: ['Collecting: a forecast needs 3 months with at least 3 captured starts or 3 full-charge rests each.', '']
};
function renderSoh(h) {
  if (!h) return;
  const monthName = ym => new Intl.DateTimeFormat('en-GB', {month: 'short', year: 'numeric'}).format(new Date(`${ym}-15`));
  setText('soh-value', h.score === null ? '--' : `${h.score}%`, h.score === null ? '' : h.score >= 60 ? 'good' : h.score >= 30 ? 'caution' : 'bad');
  const [text, tone] = SOH_VERDICTS[h.verdict];
  setText('soh-verdict', text, tone);
  byId('soh-early').textContent = h.early && h.verdict !== 'collecting'
    ? 'Based on less than a year of data: winter deepens dips and lowers resting voltage, so this may look worse than it is until a year has passed.' : '';
  const r = h.rest, c = h.crank;
  setText('soh-rest', r.soh === null ? 'Rest after a full charge: no full-charge rests recorded yet.'
    : `Rest after a full charge: ${r.current.toFixed(2)} V (new ${r.baseline.toFixed(2)} V, end ${r.end.toFixed(2)} V) · ${r.soh}%`, r.soh !== null && r.soh < 30 ? 'bad' : '');
  setText('soh-crank', c.soh === null ? 'Crank dips: waiting for months with 3 or more captured starts.'
    : `Crank dips${healthData.health.crank && healthData.health.crank.temp_slope_v_c !== null && healthData.health.crank.temp_slope_v_c !== undefined ? ' as at 25 °C' : ''}: ${c.current.toFixed(2)} V deep (new ${c.baseline.toFixed(2)} V, end ${c.end.toFixed(2)} V) · ${c.soh}%`, c.soh !== null && c.soh < 30 ? 'bad' : '');
  const body = document.createDocumentFragment();
  for (const m of h.history.slice().reverse()) {
    const tr = document.createElement('tr');
    for (const t of [monthName(m.month), m.rest_v === null ? '--' : `${m.rest_v.toFixed(2)} V (${m.rests})`, m.drain_mv === null ? '--' : `${m.drain_mv} mV/day`]) {
      const td = document.createElement('td');
      td.textContent = t;
      tr.append(td);
    }
    body.append(tr);
  }
  byId('soh-history').replaceChildren(body);
  byId('soh-history-wrap').hidden = !h.history.length;
}
async function refreshHealth() {
  try {
    healthData.health = JSON.parse(await request('/api/health'));
    byId('health-error').textContent = '';
    renderHealth();
    renderCrank(healthData.health.crank);
    renderSoh(healthData.health.soh);
    renderStartsTable();
  } catch (error) {
    byId('health-error').textContent = `Unable to load battery health: ${error.message}`;
  }
}
async function refreshHealthLogs() {
  try {
    const rows = parseCsv(await request('/api/starts'), 'timestamp_local,type,before_v,min_v,below_ms,after_v,battery_temp_c');
    healthData.starts = rows.map(f => ({date: new Date(f[0]), type: f[1], before: num(f[2]), min: num(f[3]), below: num(f[4]), after: num(f[5]), temp: num(f[6])}));
    renderStartsTable();
    byId('starts-empty').hidden = healthData.starts.length > 0;
    byId('starts-empty').textContent = 'No engine starts recorded yet.';
    const captured = healthData.starts.filter(st => st.min !== null).length;
    byId('starts-meta').textContent = `${healthData.starts.length} recent starts, ${captured} with the dip captured, newest first`;
    byId('starts-error').textContent = '';
  } catch (error) {
    byId('starts-error').textContent = `Unable to load starts: ${error.message}`;
  }
  try {
    const rows = parseCsv(await request('/api/trips'), 'timestamp_local,type,minutes,peak_v,avg_v,before_v');
    const drives = rows.map(f => ({date: new Date(f[0]), charger: f[1] === 'charger', minutes: num(f[2]), peak: num(f[3]), avg: num(f[4]), before: num(f[5])}));
    const shortMin = healthData.health ? healthData.health.drives.short_min : 10;
    const fragment = document.createDocumentFragment();
    for (const drive of drives.reverse().slice(0, 20)) {
      const tr = document.createElement('tr');
      const when = tallinn.format(drive.date);
      const cells = [[when.slice(5, 16), ''],
        [drive.charger ? `${minutesText(drive.minutes)}, charger` : minutesText(drive.minutes), ''],
        drive.peak === null ? ['--', ''] : [drive.peak.toFixed(2), 'V'],
        drive.avg === null ? ['--', ''] : [drive.avg.toFixed(2), 'V'],
        drive.before === null ? ['--', ''] : [drive.before.toFixed(2), 'V']];
      cells.forEach(([text, unit], i) => {
        const td = document.createElement('td');
        td.textContent = text;
        if (unit) {
          const span = document.createElement('span');
          span.className = 'wide-only';
          span.textContent = `\u00a0${unit}`;
          td.append(span);
        }
        if (i === 0) {
          const year = document.createElement('span');
          year.className = 'wide-only';
          year.textContent = when.slice(0, 5);  // the year is dropped on narrow screens
          td.prepend(year);
        }
        if (i === 1 && !drive.charger && drive.minutes < shortMin) td.className = 'caution';
        tr.append(td);
      });
      fragment.append(tr);
    }
    byId('drives').replaceChildren(fragment);
    byId('drives-empty').hidden = drives.length > 0;
    byId('drives-empty').textContent = 'No drives recorded yet.';
    byId('drives-error').textContent = '';
  } catch (error) {
    byId('drives-error').textContent = `Unable to load drives: ${error.message}`;
  }
  try {
    const rows = parseCsv(await request('/api/park'), 'parked_local,parked_h,settled_h,early_mv_h,verdict,start_v,lowest_v,hourly_v');
    healthData.parks = rows.map(f => ({date: new Date(f[0]), parkedH: num(f[1]), settledH: num(f[2]), earlyMvH: num(f[3]),
      verdict: f[4], hourly: (f[7] || '').split(';').map(v => v === '' ? null : Number(v))}));
    const fragment = document.createDocumentFragment();
    for (const pk of healthData.parks.slice().reverse()) {
      const tr = document.createElement('tr');
      const cells = [tallinn.format(pk.date).slice(5, 16), pk.parkedH < 48 ? `${Math.round(pk.parkedH)} h` : `${(pk.parkedH / 24).toFixed(1)} days`,
        pk.settledH === null ? '--' : `after ${pk.settledH} h`, pk.earlyMvH === null ? '--' : `${pk.earlyMvH.toFixed(1)} mV/h`,
        pk.verdict === 'awake' ? 'Stayed awake' : pk.verdict === 'asleep' ? 'Asleep' : '--'];
      cells.forEach((text, i) => {
        const td = document.createElement('td');
        td.textContent = text;
        if (i === 4 && pk.verdict === 'awake') td.className = 'bad';
        tr.append(td);
      });
      fragment.append(tr);
    }
    byId('parks').replaceChildren(fragment);
    byId('parks-wrap').hidden = !healthData.parks.length;
    byId('parks-error').textContent = '';
    drawParked();
  } catch (error) {
    byId('parks-error').textContent = `Unable to load parked periods: ${error.message}`;
  }
  try {
    const rows = parseCsv(await request('/api/daily'), 'date,min_v,max_v,avg_v,rested_min_v,readings,starts');
    healthData.daily = rows.map(f => ({date: f[0], min: num(f[1]), max: num(f[2]), avg: num(f[3]), restMin: num(f[4]), readings: num(f[5]), starts: num(f[6])}));
    byId('daily-error').textContent = '';
  } catch (error) {
    byId('daily-error').textContent = `Unable to load daily summaries: ${error.message}`;
  }
  drawStarts();
  drawDaily();
}
function drawStarts() {
  const c = setupCanvas(byId('starts-canvas'));
  if (!c) return;
  const items = healthData.starts.filter(st => st.min !== null).slice(-40);
  if (!items.length) { emptyChart(c, 'Captured cranks appear here'); return; }
  const crank = healthData.health ? healthData.health.crank_v : 11.5;
  const lo = Math.min(...items.map(st => st.min)), hi = Math.max(...items.map(st => st.before ?? st.min));
  const weak = weakCrankV();
  const f = chartFrame(c, Math.min(lo, weak), Math.max(hi, crank), [{v: crank, label: `${crank.toFixed(1)} V threshold`}, {v: weak, label: `${weak.toFixed(1)} V weak`}]);
  const slot = f.pw / Math.max(items.length, 8);
  const ctx = c.ctx;
  items.forEach((st, i) => {
    const x = f.pad.l + slot * (i + 0.5);
    const top = f.y(st.before ?? st.min), bottom = f.y(st.min);
    ctx.fillStyle = chartColors.band;
    ctx.fillRect(x - slot * 0.3, top, slot * 0.6, Math.max(2, bottom - top));
    ctx.fillStyle = st.min < weak ? chartColors.clip : chartColors.line;
    ctx.fillRect(x - slot * 0.3, bottom - 2, slot * 0.6, 3);
  });
  ctx.fillStyle = chartColors.label;
  ctx.textAlign = 'left';
  ctx.textBaseline = 'top';
  ctx.fillText(tallinn.format(items[0].date).slice(0, 10), f.pad.l, f.pad.t + f.ph + 8);
  ctx.textAlign = 'right';
  ctx.fillText(tallinn.format(items[items.length - 1].date).slice(0, 10), f.pad.l + slot * items.length, f.pad.t + f.ph + 8);
}
function drawDaily() {
  const c = setupCanvas(byId('daily-canvas'));
  if (!c) return;
  const days = healthData.daily.slice(-89);
  const t = healthData.health && healthData.health.today;
  if (t && t.readings > 0) days.push({date: 'today', min: t.min_v, max: t.max_v, avg: t.avg_v});
  if (!days.length) { emptyChart(c, 'Daily summaries appear after the first readings'); return; }
  const lo = Math.min(...days.map(d => d.min)), hi = Math.max(...days.map(d => d.max));
  const f = chartFrame(c, lo, hi, REFERENCES);
  const slot = f.pw / Math.max(days.length, 14);
  const ctx = c.ctx;
  ctx.fillStyle = chartColors.band;
  days.forEach((d, i) => {
    const top = f.y(d.max);
    ctx.fillRect(f.pad.l + slot * i + slot * 0.2, top, slot * 0.6, Math.max(2, f.y(d.min) - top));
  });
  ctx.strokeStyle = chartColors.line;
  ctx.lineWidth = 1.5;
  ctx.beginPath();
  days.forEach((d, i) => {
    const x = f.pad.l + slot * (i + 0.5), yy = f.y(d.avg);
    if (i) ctx.lineTo(x, yy); else ctx.moveTo(x, yy);
  });
  ctx.stroke();
  ctx.fillStyle = chartColors.label;
  ctx.textBaseline = 'top';
  const every = Math.max(1, Math.ceil(days.length / 8));
  days.forEach((d, i) => {
    if (i % every && i !== days.length - 1) return;
    ctx.textAlign = 'center';
    ctx.fillText(d.date === 'today' ? 'today' : d.date.slice(5), f.pad.l + slot * (i + 0.5), f.pad.t + f.ph + 8);
  });
  const full = healthData.daily.length;
  byId('daily-caption').textContent = `${full} full ${full === 1 ? 'day' : 'days'}${t && t.readings ? ' plus today' : ''} · band: lowest to highest · line: daily average · dashed: ${refText()}`;
}
window.addEventListener('resize', () => { if (view === 'health') { drawStarts(); drawDaily(); drawParked(); } });

// ---- settings forms ----
const MQTT_ERRORS = {
  '-4': 'The server did not answer in time.',
  '-3': 'The connection dropped.',
  '-2': 'Cannot reach the server (internet, address or TLS).',
  '-1': 'Disconnected.',
  '1': 'The server refused the protocol version.',
  '2': 'The server refused the client ID.',
  '3': 'The server is unavailable.',
  '4': 'Wrong user name or password.',
  '5': 'Not authorised.'
};
const HOTSPOT_STATES = {
  connected: ['Connected', 'good'],
  joining: ['Joining', 'caution'],
  not_found: ['Not found', 'bad'],
  rejected: ['Refused', 'bad'],
  lost: ['Connection lost', 'bad'],
  waiting: ['Not connected', 'caution']
};
function netRow(prefix, name, state, tone, detail) {
  byId(`net-${prefix}-name`).textContent = name;
  setText(`net-${prefix}-state`, state, tone);
  byId(`net-${prefix}-detail`).textContent = detail;
}
async function refreshNetwork() {
  try {
    const n = JSON.parse(await request('/api/network'));
    const clients = n.ap.clients;
    netRow('ap', n.ap.name, 'On', 'good', `${n.ap.address} · ${clients} ${clients === 1 ? 'device' : 'devices'} connected`);
    const h = n.hotspot;
    if (!h.configured) {
      netRow('hotspot', 'Not set up', 'Off', '', 'Set HOTSPOT_SSID and HOTSPOT_PASSWORD to send data to Home Assistant.');
    } else {
      const [label, tone] = HOTSPOT_STATES[h.state] || ['Unknown', 'caution'];
      const parts = [];
      if (h.state === 'connected') parts.push(`${h.address} or ${h.local_name}`, `signal ${h.rssi} dBm`, `connected ${duration(h.connected_s)}`);
      if (h.state === 'not_found') parts.push('Is the phone hotspot on and in range?');
      if (h.state === 'rejected') parts.push('Check the hotspot password.');
      if (h.retry_s !== null) parts.push(`next try in ${duration(h.retry_s)}`);
      if (h.clock_synced_s !== null) parts.push(`clock set from the internet ${duration(h.clock_synced_s)} ago`);
      netRow('hotspot', h.name, label, tone, parts.join(' · '));
    }
    const m = n.mqtt;
    const sent = m.published_s === null ? 'Nothing sent yet.' : `Last sent ${duration(m.published_s)} ago.`;
    if (!m.configured) {
      netRow('mqtt', m.host || 'Not set up', 'Off', '', m.host ? 'Needs the phone hotspot.' : 'Set MQTT_HOST to send data to Home Assistant.');
    } else if (m.connected) {
      netRow('mqtt', `${m.host}:${m.port}`, 'Connected', 'good', `${m.tls ? 'TLS' : 'Unencrypted'} · connected ${duration(m.connected_s)} · ${sent}`);
    } else if (h.state !== 'connected') {
      netRow('mqtt', `${m.host}:${m.port}`, 'Waiting', 'caution', `Connects once the hotspot is up. ${sent}`);
    } else if (!m.tried) {
      netRow('mqtt', `${m.host}:${m.port}`, 'Connecting', 'caution', sent);
    } else {
      netRow('mqtt', `${m.host}:${m.port}`, 'Failing', 'bad', `${MQTT_ERRORS[m.error] || `Error ${m.error}.`} Retrying every 10 s.`);
    }
    byId('net-message').textContent = '';
  } catch (error) {
    byId('net-message').className = 'message error';
    byId('net-message').textContent = `Unable to read network status: ${error.message}`;
  }
}
// ---- firmware and connections ----
function postFields(path, fields, timeout = 10000) {
  return request(path, {method: 'POST', headers: {'Content-Type': 'application/x-www-form-urlencoded'},
    body: new URLSearchParams(fields), timeout});
}
function showMessage(id, text, kind = '') {
  byId(id).className = kind ? `message ${kind}` : 'message';
  byId(id).textContent = text;
}
let firmware = null;
async function refreshFirmware() {
  let u;
  try {
    u = JSON.parse(await request('/api/update'));
  } catch (error) {
    if (firmware && ['checking', 'installing', 'restarting'].includes(firmware.status)) {
      setText('fw-status', firmware.status === 'checking' ? 'Checking GitHub…' : 'Installing; the board is busy and restarts when done. Reconnect to its Wi-Fi if the page stops updating.', 'caution');
    }
    return;
  }
  firmware = u;
  byId('fw-version').textContent = u.version;
  byId('fw-auto').checked = u.auto;
  byId('fw-auto').disabled = !u.release_build;
  const interval = byId('fw-interval');
  interval.min = u.interval_min_h;
  interval.max = u.interval_max_h;
  if (document.activeElement !== interval) interval.value = u.interval_h;
  interval.disabled = !u.release_build || !u.auto;
  byId('fw-interval-save').disabled = interval.disabled;
  const checked = u.checked_s === null ? '' : ` Checked ${duration(u.checked_s)} ago.`;
  const texts = {
    checking: ['Checking GitHub for a new release…', 'caution'],
    installing: [`Downloading and installing ${u.latest}. The board restarts when done, in about a minute.`, 'caution'],
    restarting: ['Restarting into the new firmware…', 'caution'],
    failed: [u.message, 'bad'],
    available: [`Version ${u.latest} is available.${u.auto && u.release_build ? ' It installs automatically while the car is parked.' : ''}${checked}`, 'caution'],
    up_to_date: [`Up to date: ${u.latest} is the latest release.${checked}`, 'good'],
    idle: [u.online ? 'Not checked yet.' : 'Checking needs the phone hotspot for internet.', '']
  };
  const [text, tone] = texts[u.status] || texts.idle;
  setText('fw-status', u.release_build ? text
    : `${text} This is a development build, so it does not update itself. Install a release to start automatic updates.`, tone);
  const installable = u.latest && (u.newer || (!u.release_build && u.latest !== u.version));
  byId('fw-install').hidden = !installable || ['installing', 'restarting'].includes(u.status);
  byId('fw-install').textContent = `Install ${u.latest}`;
  const every = u.interval_h === 1 ? 'every hour' : `every ${u.interval_h} h`;
  byId('fw-source').textContent = `Releases from github.com/${u.repo}. ${u.auto && u.release_build
    ? `Checked ${every} while the phone hotspot is connected${u.next_check_s !== null ? `; next check in about ${duration(u.next_check_s)}` : ''}.`
    : 'Automatic checks are off; use Check for updates.'}`;
}
byId('fw-check').addEventListener('click', async () => {
  showMessage('fw-message', 'Checking…');
  try {
    await postFields('/api/update', {action: 'check'});
    showMessage('fw-message', '');
  } catch (error) {
    showMessage('fw-message', error.message, 'error');
  }
  setTimeout(refreshFirmware, 1500);
});
byId('fw-install').addEventListener('click', async () => {
  if (!confirm(`Install ${firmware.latest}? The board downloads it, restarts and is offline for about a minute.`)) return;
  showMessage('fw-message', 'Starting the install…');
  try {
    await postFields('/api/update', {action: 'install'});
    showMessage('fw-message', 'Installing. The board restarts when done; reconnect to its Wi-Fi if the page stops updating.', 'success');
  } catch (error) {
    showMessage('fw-message', error.message, 'error');
  }
  setTimeout(refreshFirmware, 1500);
});
byId('fw-auto').addEventListener('change', async event => {
  try {
    await postFields('/api/update', {action: 'auto', value: event.target.checked ? '1' : '0'});
    showMessage('fw-message', event.target.checked ? 'New releases install automatically.' : 'Automatic updates are off.', 'success');
  } catch (error) {
    event.target.checked = !event.target.checked;
    showMessage('fw-message', `Not saved: ${error.message}`, 'error');
  }
});
byId('fw-interval-form').addEventListener('submit', async event => {
  event.preventDefault();
  const input = byId('fw-interval');
  const hours = Number(input.value);
  if (!Number.isInteger(hours) || hours < Number(input.min) || hours > Number(input.max)) {
    showMessage('fw-message', `Check every ${input.min} to ${input.max} hours.`, 'error');
    return;
  }
  try {
    await postFields('/api/update', {action: 'interval', value: String(hours)});
    showMessage('fw-message', `Saved. The board checks ${hours === 1 ? 'every hour' : `every ${hours} hours`}.`, 'success');
    input.blur();
    refreshFirmware();
  } catch (error) {
    showMessage('fw-message', `Not saved: ${error.message}`, 'error');
  }
});
byId('fw-upload-form').addEventListener('submit', async event => {
  event.preventDefault();
  const file = byId('fw-file').files[0];
  if (!file) { showMessage('fw-upload-message', 'Choose firmware.bin first.', 'error'); return; }
  if (!confirm(`Install ${file.name}? The board restarts afterwards.`)) return;
  const button = byId('fw-upload');
  button.disabled = true;
  showMessage('fw-upload-message', 'Uploading and installing; this takes about 30 s…');
  try {
    const data = new FormData();
    data.append('firmware', file, file.name);
    const text = await request('/api/firmware', {method: 'POST', body: data, timeout: 180000});
    showMessage('fw-upload-message', text, 'success');
  } catch (error) {
    showMessage('fw-upload-message', error.message, 'error');
  } finally {
    button.disabled = false;
  }
});
async function loadConnections() {
  try {
    const c = JSON.parse(await request('/api/connections'));
    const form = byId('conn-form');
    form.hotspot_ssid.value = c.hotspot_ssid;
    form.hotspot_password.value = '';
    form.hotspot_password.placeholder = c.hotspot_password_set ? 'saved' : 'none';
    form.mqtt_host.value = c.mqtt_host;
    form.mqtt_port.value = c.mqtt_port;
    form.mqtt_tls.checked = c.mqtt_tls;
    form.mqtt_user.value = c.mqtt_user;
    form.mqtt_password.value = '';
    form.mqtt_password.placeholder = c.mqtt_password_set ? 'saved' : 'none';
    form.ap_password.value = '';
    form.car_name.value = c.car_name;
    form.car_name.dataset.saved = c.car_name;
    byId('conn-warning').textContent = c.ap_password_default
      ? `The ${c.ap_name} Wi-Fi uses the default password from the instructions. Set your own so nobody nearby can change the board.` : '';
  } catch (error) {
    showMessage('conn-message', `Unable to load connections: ${error.message}`, 'error');
  }
}
byId('conn-form').addEventListener('submit', async event => {
  event.preventDefault();
  const form = event.target;
  const carName = form.car_name.value.trim();
  if (/["\\]/.test(carName)) {
    showMessage('conn-message', 'The car name cannot contain quotes or backslashes.', 'error');
    return;
  }
  const fields = {car_name: carName, hotspot_ssid: form.hotspot_ssid.value.trim(), mqtt_host: form.mqtt_host.value.trim(),
    mqtt_port: form.mqtt_port.value, mqtt_tls: form.mqtt_tls.checked ? '1' : '0', mqtt_user: form.mqtt_user.value.trim()};
  for (const name of ['ap_password', 'hotspot_password', 'mqtt_password']) {
    if (form[name].value) fields[name] = form[name].value;
  }
  if (fields.ap_password && fields.ap_password.length < 8) {
    showMessage('conn-message', 'The board Wi-Fi password needs at least 8 characters.', 'error');
    return;
  }
  const newAp = carName ? `CarBatteryMonitor-${carSlug(carName).slice(0, 14).replace(/-+$/, '')}` : 'CarBatteryMonitor';
  const notes = [];
  if (carName !== form.car_name.dataset.saved && newAp !== car.ap) notes.push(`The board Wi-Fi becomes ${newAp}.`);
  if (fields.ap_password) notes.push('It uses the new password.');
  if (!confirm(notes.length ? `Save and restart? ${notes.join(' ')} Reconnect to it afterwards.` : 'Save and restart the board?')) return;
  const button = byId('conn-save');
  button.disabled = true;
  showMessage('conn-message', 'Saving…');
  try {
    showMessage('conn-message', await postFields('/api/connections', fields), 'success');
  } catch (error) {
    showMessage('conn-message', `Not saved: ${error.message}`, 'error');
  } finally {
    button.disabled = false;
  }
});
async function loadSettings() {
  try {
    const cfg = JSON.parse(await request('/api/settings'));
    const form = byId('settings-form');
    form.sleep_min.value = Math.round(cfg.sleep_s / 60);
    form.awake_s.value = cfg.awake_s;
    form.measure_s.value = cfg.measure_s;
    form.low_warn_v.value = cfg.low_warn_v.toFixed(2);
    form.crank_v.value = cfg.crank_v.toFixed(1);
    form.weak_crank_v.value = cfg.weak_crank_v.toFixed(1);
    form.deep_sleep.checked = cfg.deep_sleep_enabled;
    deepSleepNote();
    const bform = byId('battery-form');
    bform.battery_type.value = cfg.battery_type;
    bform.capacity_ah.value = cfg.capacity_ah || '';
    bform.battery_fitted.value = cfg.battery_fitted || '';
    bform.battery_fitted.max = new Date(Date.now() - new Date().getTimezoneOffset() * 60000).toISOString().slice(0, 10);
    byId('cal-factor').textContent = cfg.calibration.toFixed(4);
    showTempOffset(cfg);
  } catch (error) {
    byId('settings-message').className = 'message error';
    byId('settings-message').textContent = `Unable to load settings: ${error.message}`;
  }
}
function showTempOffset(cfg) {
  if (cfg.temp_offset_c === undefined) return;
  byId('tcal-offset').textContent = `${cfg.temp_offset_c > 0 ? '+' : ''}${cfg.temp_offset_c.toFixed(1)} °C`;
  byId('tcal-submit').disabled = !cfg.temp_sensor;
  if (!cfg.temp_sensor) byId('tcal-note').textContent = 'No BME680 sensor found (SDA GPIO 6, SCL GPIO 7). Connect one to calibrate it.';
}
async function postForm(button, message, path, fields, success) {
  button.disabled = true;
  button.setAttribute('aria-busy', 'true');
  message.className = 'message';
  message.textContent = 'Saving…';
  try {
    const cfg = JSON.parse(await request(path, {
      method: 'POST',
      headers: {'Content-Type': 'application/x-www-form-urlencoded'},
      body: new URLSearchParams(fields)
    }));
    byId('cal-factor').textContent = cfg.calibration.toFixed(4);
    showTempOffset(cfg);
    message.className = 'message success';
    message.textContent = success(cfg);
    await refreshStatus();
  } catch (error) {
    message.className = 'message error';
    message.textContent = `Not saved: ${error.message}`;
  } finally {
    button.disabled = false;
    button.removeAttribute('aria-busy');
  }
}
function deepSleepNote() {
  byId('deep-sleep-note').textContent = byId('set-deep-sleep').checked
    ? 'Normal use: the board and its Wi-Fi switch off between checks, so a power bank lasts weeks.'
    : 'Stays awake with Wi-Fi on between checks: the dashboard is always reachable and power banks that switch off at low current stay on, but the board uses about 10 times more power.';
}
byId('set-deep-sleep').addEventListener('change', deepSleepNote);
byId('settings-form').addEventListener('submit', event => {
  event.preventDefault();
  const form = event.target;
  postForm(byId('settings-save'), byId('settings-message'), '/api/settings', {
    sleep_s: String(Number(form.sleep_min.value) * 60), awake_s: form.awake_s.value,
    measure_s: form.measure_s.value, low_warn_v: form.low_warn_v.value, crank_v: form.crank_v.value,
    weak_crank_v: form.weak_crank_v.value,
    deep_sleep: form.deep_sleep.checked ? '1' : '0'
  }, () => 'Settings saved. New timing applies from the next cycle.');
});
byId('crank-reset').addEventListener('click', async () => {
  if (!confirm('Record a new battery fitted today? Cranking scores and monthly history start over, and the next 20 captured starts become the reference.')) return;
  const message = byId('battery-message');
  try {
    message.className = 'message success';
    message.textContent = await request('/api/crank/reset', {method: 'POST'});
    loadSettings();
    refreshHealth();
  } catch (error) {
    message.className = 'message error';
    message.textContent = `Not reset: ${error.message}`;
  }
});
byId('battery-form').addEventListener('submit', event => {
  event.preventDefault();
  const form = event.target;
  const ah = form.capacity_ah.value.trim();
  if (ah && !(Number(ah) >= 2 && Number(ah) <= 250)) {
    byId('battery-message').className = 'message error';
    byId('battery-message').textContent = 'Capacity must be 2 to 250 Ah, or empty if unknown.';
    return;
  }
  postForm(byId('battery-save'), byId('battery-message'), '/api/settings',
    {battery_type: form.battery_type.value, capacity_ah: ah || '0', battery_fitted: form.battery_fitted.value},
    cfg => {
      loadSettings();  // the warning and crank levels follow the type
      return `Saved: ${form.battery_type.selectedOptions[0].text}${cfg.capacity_ah ? `, ${cfg.capacity_ah} Ah` : ''}. Warning ${cfg.low_warn_v.toFixed(2)} V, crank threshold ${cfg.crank_v.toFixed(1)} V.`;
    });
});
byId('cal-form').addEventListener('submit', event => {
  event.preventDefault();
  const actual = event.target.actual.value;
  if (!actual) {
    byId('cal-message').className = 'message error';
    byId('cal-message').textContent = 'Enter the multimeter reading first.';
    return;
  }
  postForm(byId('cal-submit'), byId('cal-message'), '/api/calibrate', {actual},
    cfg => `Calibrated. Readings now match ${Number(actual).toFixed(2)} V (factor ${cfg.calibration.toFixed(4)}).`);
});
byId('cal-reset').addEventListener('click', () => {
  if (!confirm('Reset the calibration factor to 1.0000?')) return;
  postForm(byId('cal-reset'), byId('cal-message'), '/api/calibrate', {reset: '1'}, () => 'Calibration reset to 1.0000.');
});

byId('tcal-form').addEventListener('submit', event => {
  event.preventDefault();
  const actual = event.target.actual.value;
  if (!actual) {
    byId('tcal-message').className = 'message error';
    byId('tcal-message').textContent = 'Enter the thermometer reading first.';
    return;
  }
  postForm(byId('tcal-submit'), byId('tcal-message'), '/api/calibrate-temp', {actual},
    cfg => `Calibrated. The sensor now reads ${Number(actual).toFixed(1)} °C (correction ${cfg.temp_offset_c > 0 ? '+' : ''}${cfg.temp_offset_c.toFixed(1)} °C).`);
});
byId('tcal-reset').addEventListener('click', () => {
  if (!confirm('Remove the temperature correction?')) return;
  postForm(byId('tcal-reset'), byId('tcal-message'), '/api/calibrate-temp', {reset: '1'}, () => 'Temperature correction removed.');
});

// ---- views ----
let view = 'overview';
function showView() {
  view = {'#live': 'live', '#settings': 'settings', '#health': 'health'}[location.hash] || 'overview';
  for (const name of ['overview', 'health', 'live', 'settings']) byId(`view-${name}`).hidden = view !== name;
  document.querySelectorAll('.tab').forEach(tab => {
    if (tab.dataset.view === view) tab.setAttribute('aria-current', 'page');
    else tab.removeAttribute('aria-current');
  });
  // Poll live only while it is visible, so the board can go back to sleep.
  if (view === 'live' && !document.hidden) startLive(); else stopLive();
  if (view === 'overview') refreshLogs();
  if (view === 'health') { refreshHealth(); refreshHealthLogs(); }
  if (view === 'settings') { loadSettings(); refreshNetwork(); refreshFirmware(); loadConnections(); }
}
window.addEventListener('hashchange', showView);
document.addEventListener('visibilitychange', () => {
  if (view === 'live' && !document.hidden) startLive(); else stopLive();
});
refreshStatus();
showView();
setInterval(refreshStatus, 2000);
setInterval(() => { if (view === 'overview') refreshLogs(); }, 10000);
setInterval(() => { if (view === 'health') refreshHealth(); }, 10000);
setInterval(() => { if (view === 'health') refreshHealthLogs(); }, 60000);
setInterval(() => { if (view === 'settings') { refreshNetwork(); refreshFirmware(); } }, 5000);
</script>
</body>
</html>)HTML";
