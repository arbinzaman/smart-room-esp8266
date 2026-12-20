#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ESP8266mDNS.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecureBearSSL.h>
#include <EEPROM.h>
#include <DHT.h>

// ==================== WIFI CONFIGURATION ====================
#include "secrets.h" // Copy secrets.example.h -> secrets.h and set WIFI_SSID / WIFI_PASSWORD
const char* MDNS_HOSTNAME       = "smartroom"; // Accessible at http://smartroom.local
const char* CLOUD_TELEMETRY_URL = "https://smart-room-esp8266.vercel.app/api/telemetry";

// ==================== HARDWARE PIN DEFINITIONS ====================
// Adjust these if your soldered veroboard wiring differs
#define DHT_PIN         D4    // GPIO2  - Default DHT11 pin (auto-detected on boot if enabled)
#define DHT_TYPE        DHT11 // Sensor model: DHT11
#define DHT_AUTO_DETECT true  // true = scan free pins for DHT11/DHT22 on boot
#define MQ_PIN          A0    // ADC0   - MQ-series Gas/Smoke analog output (0-1023)
#define TRIG_PIN        D6    // GPIO12 - HC-SR04 Ultrasonic TRIG pin (verified by PinScanner)
#define ECHO_PIN        D5    // GPIO14 - HC-SR04 Ultrasonic ECHO pin (verified by PinScanner)
#define BUZZER_PIN      D1    // GPIO5  - Default buzzer pin (changeable in Web UI & saved in EEPROM)

// ==================== ALLOWED FREE PINS & EEPROM CONFIG ====================
// Excludes D6 (TRIG) and D5 (ECHO) so ultrasonic wiring is never disturbed
const uint8_t FREE_PINS[]      = {D1, D2, D3, D4, D7, D8, D0};
const char*   FREE_PIN_NAMES[] = {"D1", "D2", "D3", "D4", "D7", "D8", "D0"};
const int     NUM_FREE_PINS    = sizeof(FREE_PINS) / sizeof(FREE_PINS[0]);

const int     EEPROM_SIZE      = 64;
const uint8_t EEPROM_MAGIC_0   = 0x53; // 'S'
const uint8_t EEPROM_MAGIC_1   = 0x52; // 'R'

// ==================== TIMING & DEFAULT THRESHOLDS ====================
const unsigned long DHT_INTERVAL_MS      = 2500UL;
const unsigned long GAS_INTERVAL_MS      = 500UL;
const unsigned long DIST_INTERVAL_MS     = 200UL;
const unsigned long WIFI_CHECK_MS        = 10000UL;
const unsigned long CLOUD_SYNC_INTERVAL_MS = 3000UL;
const unsigned long ECHO_TIMEOUT_US      = 25000UL; // ~425 cm max so loop() stays responsive
const int           GAS_HYSTERESIS       = 25;
const int           INTRUDER_HIT_TARGET  = 2;

const int GAS_MIN_THRESHOLD  = 50;
const int GAS_MAX_THRESHOLD  = 1000;
const int DIST_MIN_THRESHOLD = 5;
const int DIST_MAX_THRESHOLD = 400;

// ==================== GLOBAL OBJECTS ====================
DHT* dhtSensor = nullptr;
ESP8266WebServer server(80);
BearSSL::WiFiClientSecure cloudClient;

// ==================== SENSOR & ALERT STATE ====================
uint8_t activeDhtPin   = DHT_PIN;
uint8_t activeDhtType  = DHT_TYPE;
bool    dhtFoundOnBoot = false;
float   temperature    = NAN;
float   humidity       = NAN;
bool    dhtValid       = false;

int  gasSamples[4]   = {0, 0, 0, 0};
int  gasSampleIndex  = 0;
bool gasBufferFilled = false;
int  gasLevel        = 0;
int  gasThreshold    = 450;
bool gasAlert        = false;

float distanceCm     = -1.0f;
int   distThreshold  = 80;
bool  securityArmed  = false;
bool  intruderAlert  = false;
int   intruderHits   = 0;

// Buzzer config: mode 0="tone", 1="high" (Active-HIGH), 2="low" (Active-LOW)
uint8_t       buzzerPin       = BUZZER_PIN;
uint8_t       buzzerMode      = 0;
bool          alarmMuted      = false;
bool          buzzerActive    = false;
bool          buzzerOutputOn  = false;
unsigned int  buzzerActiveHz  = 0;
bool          testBeepRunning = false;
unsigned long testBeepStartMs = 0;

unsigned long lastDhtMs       = 0;
unsigned long lastGasMs       = 0;
unsigned long lastDistMs      = 0;
unsigned long lastWifiCheckMs = 0;
unsigned long lastCloudSyncMs = 0;
bool          cloudSyncLoggedOk = false;
bool          mdnsStarted     = false;
bool          wasConnected    = false;

// ==================== EMBEDDED MOBILE-FIRST PWA UI ====================
static const char INDEX_HTML[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<meta name="apple-mobile-web-app-capable" content="yes">
<meta name="mobile-web-app-capable" content="yes">
<meta name="apple-mobile-web-app-status-bar-style" content="black-translucent">
<meta name="apple-mobile-web-app-title" content="Smart Room">
<meta name="theme-color" content="#0b1120">
<link rel="icon" type="image/svg+xml" href="data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'%3E%3Crect width='64' height='64' rx='16' fill='%230f172a'/%3E%3Cpath d='M16 31L32 16l16 15v17a2 2 0 0 1-2 2H18a2 2 0 0 1-2-2z' fill='none' stroke='%2338bdf8' stroke-width='4' stroke-linejoin='round'/%3E%3Ccircle cx='32' cy='36' r='5' fill='%2322c55e'/%3E%3C/svg%3E">
<link rel="apple-touch-icon" href="data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'%3E%3Crect width='64' height='64' rx='16' fill='%230f172a'/%3E%3Cpath d='M16 31L32 16l16 15v17a2 2 0 0 1-2 2H18a2 2 0 0 1-2-2z' fill='none' stroke='%2338bdf8' stroke-width='4' stroke-linejoin='round'/%3E%3Ccircle cx='32' cy='36' r='5' fill='%2322c55e'/%3E%3C/svg%3E">
<title>Smart Room</title>
<style>
:root{
  --bg:#0b1120;
  --card:rgba(30,41,59,.58);
  --card-border:rgba(148,163,184,.16);
  --text:#f1f5f9;
  --muted:#94a3b8;
  --accent:#38bdf8;
  --safe:#22c55e;
  --warn:#f59e0b;
  --danger:#ef4444;
  --radius:20px;
}
*{box-sizing:border-box;margin:0;padding:0;-webkit-tap-highlight-color:transparent}
html,body{min-height:100%}
body{
  font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,Inter,Helvetica,Arial,sans-serif;
  background:
    radial-gradient(circle at 15% -5%,rgba(56,189,248,.18),transparent 42%),
    radial-gradient(circle at 90% 10%,rgba(99,102,241,.16),transparent 40%),
    radial-gradient(circle at 50% 100%,rgba(16,185,129,.10),transparent 45%),
    var(--bg);
  color:var(--text);
  padding:max(16px,env(safe-area-inset-top)) 16px max(24px,env(safe-area-inset-bottom));
  display:flex;
  justify-content:center;
}
.app{width:100%;max-width:460px;display:flex;flex-direction:column;gap:14px}
header{
  display:flex;align-items:center;justify-content:space-between;gap:12px;
  padding:6px 2px 2px;
}
.brand h1{font-size:1.38rem;font-weight:700;letter-spacing:-.02em;line-height:1.15}
.status-line{display:flex;align-items:center;gap:7px;margin-top:4px;font-size:.82rem;color:var(--muted)}
.dot{
  width:8px;height:8px;border-radius:50%;background:var(--safe);
  box-shadow:0 0 0 0 rgba(34,197,94,.7);
  animation:pulse 2s infinite;
}
.dot.offline{background:var(--danger);box-shadow:0 0 0 0 rgba(239,68,68,.7);animation:pulseDanger 1.5s infinite}
@keyframes pulse{
  0%{box-shadow:0 0 0 0 rgba(34,197,94,.65)}
  70%{box-shadow:0 0 0 7px rgba(34,197,94,0)}
  100%{box-shadow:0 0 0 0 rgba(34,197,94,0)}
}
@keyframes pulseDanger{
  0%{box-shadow:0 0 0 0 rgba(239,68,68,.7)}
  70%{box-shadow:0 0 0 8px rgba(239,68,68,0)}
  100%{box-shadow:0 0 0 0 rgba(239,68,68,0)}
}
.wifi-pill{
  display:flex;align-items:center;gap:8px;
  background:var(--card);border:1px solid var(--card-border);
  backdrop-filter:blur(14px);-webkit-backdrop-filter:blur(14px);
  padding:7px 12px;border-radius:999px;font-size:.78rem;color:var(--muted);
  font-variant-numeric:tabular-nums;
}
.bars{display:flex;align-items:flex-end;gap:2px;height:13px}
.bar{width:3px;border-radius:2px;background:rgba(148,163,184,.28);transition:background .3s}
.bar.on{background:var(--safe)}
.bar.warn.on{background:var(--warn)}
.bar.weak.on{background:var(--danger)}
.card{
  background:var(--card);
  border:1px solid var(--card-border);
  border-radius:var(--radius);
  padding:16px;
  backdrop-filter:blur(14px);
  -webkit-backdrop-filter:blur(14px);
  box-shadow:0 12px 32px rgba(0,0,0,.28),inset 0 1px 0 rgba(255,255,255,.05);
  transition:border-color .3s,box-shadow .3s;
}
.card.alert{
  border-color:rgba(239,68,68,.65);
  box-shadow:0 12px 32px rgba(239,68,68,.18),inset 0 1px 0 rgba(255,255,255,.06);
}
.grid-2{display:grid;grid-template-columns:1fr 1fr;gap:14px}
.metric-head{display:flex;align-items:center;justify-content:space-between;margin-bottom:10px}
.label{font-size:.82rem;font-weight:600;color:var(--muted);letter-spacing:.01em}
.icon-box{
  width:32px;height:32px;border-radius:10px;display:flex;align-items:center;justify-content:center;
  background:rgba(56,189,248,.12);color:var(--accent);
}
.icon-box.temp{background:rgba(251,146,60,.14);color:#fb923c}
.icon-box.hum{background:rgba(56,189,248,.14);color:#38bdf8}
.icon-box.gas{background:rgba(34,197,94,.14);color:var(--safe)}
.icon-box.sec{background:rgba(129,140,248,.16);color:#818cf8}
.value{
  font-size:2rem;font-weight:700;letter-spacing:-.03em;line-height:1.1;
  font-variant-numeric:tabular-nums;
}
.unit{font-size:1rem;font-weight:500;color:var(--muted);margin-left:3px}
.sub{font-size:.76rem;color:var(--muted);margin-top:6px}
.card-top{display:flex;align-items:center;justify-content:space-between;gap:10px;margin-bottom:12px}
.card-title{display:flex;align-items:center;gap:10px}
.card-title h2{font-size:.98rem;font-weight:600}
.badge{
  display:inline-flex;align-items:center;gap:5px;
  padding:4px 10px;border-radius:999px;
  font-size:.72rem;font-weight:700;letter-spacing:.03em;text-transform:uppercase;
  border:1px solid transparent;transition:all .25s;
}
.badge.safe{background:rgba(34,197,94,.16);color:#4ade80;border-color:rgba(34,197,94,.3)}
.badge.warn{background:rgba(245,158,11,.16);color:#fbbf24;border-color:rgba(245,158,11,.35)}
.badge.danger{
  background:rgba(239,68,68,.2);color:#f87171;border-color:rgba(239,68,68,.5);
  animation:badgePulse 1.1s infinite;
}
.badge.neutral{background:rgba(148,163,184,.14);color:#cbd5e1;border-color:rgba(148,163,184,.25)}
@keyframes badgePulse{0%,100%{opacity:1}50%{opacity:.6}}
.gas-row{display:flex;align-items:baseline;justify-content:space-between;margin-bottom:10px}
.meter{
  position:relative;height:11px;border-radius:999px;
  background:rgba(15,23,42,.75);border:1px solid rgba(148,163,184,.14);
  overflow:visible;
}
.meter-fill{
  height:100%;width:0%;border-radius:999px;
  background:linear-gradient(90deg,#22c55e,#4ade80);
  transition:width .45s ease,background .35s ease;
}
.meter-marker{
  position:absolute;top:-3px;bottom:-3px;width:2px;border-radius:2px;
  background:#f8fafc;box-shadow:0 0 6px rgba(255,255,255,.7);
  transition:left .3s ease;
}
.meter-scale{
  display:flex;justify-content:space-between;margin-top:6px;
  font-size:.72rem;color:var(--muted);font-variant-numeric:tabular-nums;
}
.sec-row{display:flex;align-items:center;justify-content:space-between;gap:12px}
.dist-val{font-size:1.75rem;font-weight:700;letter-spacing:-.02em;font-variant-numeric:tabular-nums}
.switch{position:relative;display:inline-block;width:54px;height:31px;flex-shrink:0}
.switch input{opacity:0;width:0;height:0}
.slider{
  position:absolute;inset:0;cursor:pointer;border-radius:999px;
  background:rgba(71,85,105,.7);border:1px solid rgba(148,163,184,.25);
  transition:.25s;
}
.slider:before{
  content:"";position:absolute;height:25px;width:25px;left:2px;top:2px;
  background:#fff;border-radius:50%;transition:.25s;
  box-shadow:0 2px 6px rgba(0,0,0,.35);
}
input:checked + .slider{background:linear-gradient(135deg,#22c55e,#16a34a);border-color:rgba(34,197,94,.5)}
input:checked + .slider:before{transform:translateX(23px)}
.arm-wrap{display:flex;align-items:center;gap:10px}
.arm-text{font-size:.78rem;font-weight:600;color:var(--muted);min-width:52px;text-align:right}
.arm-text.armed{color:#4ade80}
.alert-banner{
  display:none;align-items:center;gap:10px;margin-top:12px;
  padding:10px 12px;border-radius:12px;
  background:rgba(239,68,68,.18);border:1px solid rgba(239,68,68,.55);
  color:#fecaca;font-size:.84rem;font-weight:600;
  animation:bannerGlow 1.1s infinite;
}
.alert-banner.show{display:flex}
@keyframes bannerGlow{0%,100%{background:rgba(239,68,68,.18)}50%{background:rgba(239,68,68,.30)}}
.actions{display:grid;grid-template-columns:1fr 1fr;gap:12px}
.btn{
  appearance:none;border:1px solid var(--card-border);border-radius:14px;
  padding:13px 14px;font-size:.9rem;font-weight:600;color:var(--text);
  background:rgba(51,65,85,.55);cursor:pointer;
  display:flex;align-items:center;justify-content:center;gap:8px;
  transition:transform .12s,background .2s,border-color .2s;
}
.btn:active{transform:scale(.97)}
.btn.primary{background:rgba(56,189,248,.16);border-color:rgba(56,189,248,.35);color:#7dd3fc}
.btn.mute-hot{
  background:rgba(239,68,68,.24);border-color:rgba(239,68,68,.65);color:#fecaca;
  animation:badgePulse 1s infinite;
}
.btn.muted{background:rgba(245,158,11,.15);border-color:rgba(245,158,11,.4);color:#fde68a}
.drawer-head{
  width:100%;display:flex;align-items:center;justify-content:space-between;
  background:none;border:none;color:var(--text);cursor:pointer;font-size:.94rem;font-weight:600;
}
.drawer-head svg{transition:transform .25s;color:var(--muted)}
.drawer.open .drawer-head .chev{transform:rotate(180deg)}
.drawer-body{display:none;padding-top:14px;margin-top:12px;border-top:1px solid rgba(148,163,184,.14)}
.drawer.open .drawer-body{display:block}
.field{margin-bottom:14px}
.field-top{display:flex;justify-content:space-between;align-items:center;margin-bottom:6px;font-size:.82rem}
.field-val{font-weight:700;color:var(--accent);font-variant-numeric:tabular-nums}
input[type=range]{
  -webkit-appearance:none;width:100%;height:6px;border-radius:999px;
  background:rgba(15,23,42,.85);outline:none;border:1px solid rgba(148,163,184,.16);
}
input[type=range]::-webkit-slider-thumb{
  -webkit-appearance:none;width:20px;height:20px;border-radius:50%;
  background:var(--accent);cursor:pointer;border:2px solid #0b1120;
  box-shadow:0 2px 8px rgba(56,189,248,.5);
}
.save-btn{width:100%;background:linear-gradient(135deg,#0284c7,#2563eb);border:none;color:#fff}
.hw-divider{border:none;border-top:1px solid rgba(148,163,184,.14);margin:16px 0 13px}
.hw-title{font-size:.86rem;font-weight:700;color:var(--text);margin-bottom:4px}
.hw-info{font-size:.76rem;color:var(--muted);margin-bottom:12px}
.hw-sublabel{font-size:.78rem;font-weight:600;color:var(--muted);margin-bottom:7px}
.pill-row{display:grid;grid-template-columns:repeat(3,1fr);gap:8px;margin-bottom:12px}
.pin-grid{display:grid;grid-template-columns:repeat(4,1fr);gap:8px}
.pill-btn{
  appearance:none;border:1px solid rgba(148,163,184,.22);border-radius:10px;
  padding:8px 6px;font-size:.78rem;font-weight:600;color:#cbd5e1;
  background:rgba(15,23,42,.55);cursor:pointer;transition:all .18s;
}
.pill-btn:active{transform:scale(.96)}
.pill-btn.active{
  background:rgba(56,189,248,.22);border-color:rgba(56,189,248,.75);color:#7dd3fc;
  box-shadow:0 0 12px rgba(56,189,248,.18);
}
.pill-btn:disabled{opacity:.35;cursor:not-allowed;text-decoration:line-through}
.scan-btn{
  width:100%;padding:11px 14px;font-size:.86rem;
  background:rgba(99,102,241,.16);border-color:rgba(129,140,248,.38);color:#c7d2fe;
}
.scan-banner{
  display:none;flex-direction:column;gap:10px;
  border-color:rgba(56,189,248,.5);background:rgba(15,23,42,.82);
}
.scan-banner.show{display:flex}
.scan-status{font-size:.94rem;font-weight:700;color:#f8fafc;text-align:center}
.scan-sub{font-size:.76rem;color:var(--muted);text-align:center}
.scan-actions{display:grid;grid-template-columns:1.5fr 1fr;gap:10px}
.btn.heard{
  background:linear-gradient(135deg,#22c55e,#16a34a);border:none;color:#fff;font-size:.86rem;padding:11px 12px;
}
footer{
  text-align:center;font-size:.76rem;color:var(--muted);padding:4px 0 8px;
  font-variant-numeric:tabular-nums;
}
.toast{
  position:fixed;left:50%;bottom:max(20px,env(safe-area-inset-bottom));
  transform:translate(-50%,16px);opacity:0;pointer-events:none;
  background:#0f172a;border:1px solid rgba(56,189,248,.4);color:#e2e8f0;
  padding:9px 16px;border-radius:999px;font-size:.82rem;font-weight:600;
  box-shadow:0 10px 28px rgba(0,0,0,.45);transition:all .25s;z-index:20;
}
.toast.show{opacity:1;transform:translate(-50%,0)}
</style>
</head>
<body>
<div class="app">
  <header>
    <div class="brand">
      <h1>Smart Room</h1>
      <div class="status-line">
        <span id="statusDot" class="dot"></span>
        <span id="statusText">Connecting...</span>
      </div>
    </div>
    <div class="wifi-pill" title="Wi-Fi Signal Strength">
      <div class="bars" id="wifiBars">
        <div class="bar" style="height:4px"></div>
        <div class="bar" style="height:7px"></div>
        <div class="bar" style="height:10px"></div>
        <div class="bar" style="height:13px"></div>
      </div>
      <span id="wifiRssi">-- dBm</span>
    </div>
  </header>

  <section class="grid-2">
    <div class="card">
      <div class="metric-head">
        <span class="label">Temperature</span>
        <div class="icon-box temp">
          <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M14 14.76V3.5a2.5 2.5 0 0 0-5 0v11.26a4.5 4.5 0 1 0 5 0z"/></svg>
        </div>
      </div>
      <div class="value"><span id="tempVal">--</span><span class="unit">&deg;C</span></div>
      <div class="sub">DHT11 Sensor</div>
    </div>

    <div class="card">
      <div class="metric-head">
        <span class="label">Humidity</span>
        <div class="icon-box hum">
          <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M12 2.69l5.66 5.66a8 8 0 1 1-11.31 0z"/></svg>
        </div>
      </div>
      <div class="value"><span id="humVal">--</span><span class="unit">%</span></div>
      <div class="sub">Relative Humidity</div>
    </div>
  </section>

  <section class="card" id="gasCard">
    <div class="card-top">
      <div class="card-title">
        <div class="icon-box gas" id="gasIcon">
          <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M17.7 7.7a2.5 2.5 0 1 1 1.8 4.3H2"/><path d="M9.6 4.6A2 2 0 1 1 11 8H2"/><path d="M12.6 19.4A2 2 0 1 0 14 16H2"/></svg>
        </div>
        <div>
          <h2>Air Quality / Gas &amp; Smoke</h2>
          <div class="sub" style="margin-top:2px">MQ-Series Analog Sensor</div>
        </div>
      </div>
      <span class="badge safe" id="gasBadge">Safe</span>
    </div>
    <div class="gas-row">
      <div class="value" style="font-size:1.75rem"><span id="gasVal">--</span><span class="unit">/ 1023</span></div>
      <span class="sub" style="margin:0">Limit: <strong id="gasLimitLabel" style="color:var(--text)">450</strong></span>
    </div>
    <div class="meter">
      <div class="meter-fill" id="gasFill"></div>
      <div class="meter-marker" id="gasMarker" style="left:44%"></div>
    </div>
    <div class="meter-scale"><span>0 Safe</span><span>512</span><span>1023 High</span></div>
  </section>

  <section class="card" id="secCard">
    <div class="card-top">
      <div class="card-title">
        <div class="icon-box sec">
          <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M12 22s8-4 8-10V5l-8-3-8 3v7c0 6 8 10 8 10z"/></svg>
        </div>
        <div>
          <h2>Door / Room Security</h2>
          <div class="sub" style="margin-top:2px">HC-SR04 Ultrasonic &middot; Alert &lt; <span id="distLimitLabel">80</span> cm</div>
        </div>
      </div>
      <span class="badge neutral" id="secBadge">Disarmed</span>
    </div>
    <div class="sec-row">
      <div>
        <div class="dist-val" id="distVal">--</div>
        <div class="sub" id="distSub" style="margin-top:3px">Waiting for reading</div>
      </div>
      <div class="arm-wrap">
        <span class="arm-text" id="armText">Disarmed</span>
        <label class="switch" aria-label="Arm or Disarm Security">
          <input type="checkbox" id="armToggle">
          <span class="slider"></span>
        </label>
      </div>
    </div>
    <div class="alert-banner" id="intruderBanner">
      <svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><path d="M10.29 3.86L1.82 18a2 2 0 0 0 1.71 3h16.94a2 2 0 0 0 1.71-3L13.71 3.86a2 2 0 0 0-3.42 0z"/><line x1="12" y1="9" x2="12" y2="13"/><line x1="12" y1="17" x2="12.01" y2="17"/></svg>
      <span>Intrusion Detected! Door/room zone breached.</span>
    </div>
  </section>

  <section class="actions">
    <button class="btn primary" id="testBtn" type="button">
      <svg width="17" height="17" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polygon points="11 5 6 9 2 9 2 15 6 15 11 19 11 5"/><path d="M15.54 8.46a5 5 0 0 1 0 7.07"/><path d="M19.07 4.93a10 10 0 0 1 0 14.14"/></svg>
      Test Buzzer
    </button>
    <button class="btn" id="muteBtn" type="button">
      <svg width="17" height="17" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polygon points="11 5 6 9 2 9 2 15 6 15 11 19 11 5"/><line x1="23" y1="9" x2="17" y2="15"/><line x1="17" y1="9" x2="23" y2="15"/></svg>
      <span id="muteLabel">Mute Alarm</span>
    </button>
  </section>

  <button class="btn scan-btn" id="scanBuzBtn" type="button">
    <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><circle cx="11" cy="11" r="8"/><line x1="21" y1="21" x2="16.65" y2="16.65"/></svg>
    Auto-Find Buzzer Pin
  </button>

  <section class="card scan-banner" id="scanBanner">
    <div>
      <div class="scan-status" id="scanStatus">Starting buzzer pin sweep...</div>
      <div class="scan-sub" id="scanSub">Listen closely &mdash; tap the green button the moment you hear a beep</div>
    </div>
    <div class="scan-actions">
      <button class="btn heard" id="heardBtn" type="button">I Heard It! Save</button>
      <button class="btn" id="stopScanBtn" type="button" style="padding:11px 12px;font-size:.86rem">Stop</button>
    </div>
  </section>

  <section class="card drawer" id="settingsDrawer">
    <button class="drawer-head" id="drawerToggle" type="button">
      <span style="display:flex;align-items:center;gap:9px">
        <svg width="17" height="17" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" style="color:var(--accent)"><circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09A1.65 1.65 0 0 0 9 19.4a1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06a1.65 1.65 0 0 0 .33-1.82 1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09A1.65 1.65 0 0 0 4.6 9a1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06a1.65 1.65 0 0 0 1.82.33H9a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06a1.65 1.65 0 0 0-.33 1.82V9c.26.6.77 1.02 1.41 1.09H21a2 2 0 1 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1z"/></svg>
        Alert Threshold Settings
      </span>
      <svg class="chev" width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polyline points="6 9 12 15 18 9"/></svg>
    </button>
    <div class="drawer-body">
      <div class="field">
        <div class="field-top">
          <label for="gasRange">Gas / Smoke Alert Threshold</label>
          <span class="field-val" id="gasRangeVal">450</span>
        </div>
        <input type="range" id="gasRange" min="50" max="1000" step="5" value="450">
      </div>
      <div class="field">
        <div class="field-top">
          <label for="distRange">Intrusion Distance Threshold</label>
          <span class="field-val"><span id="distRangeVal">80</span> cm</span>
        </div>
        <input type="range" id="distRange" min="5" max="400" step="5" value="80">
      </div>
      <button class="btn save-btn" id="saveThreshBtn" type="button">Save Thresholds</button>
      <hr class="hw-divider">
      <div class="hw-title">Hardware &amp; Buzzer Pin Finder</div>
      <div class="hw-info" id="hwInfo">Ultrasonic: D6/D5 &middot; Gas: A0 &middot; DHT: --</div>
      <div class="hw-sublabel">Buzzer Mode (tap to test &amp; save)</div>
      <div class="pill-row" id="modePills">
        <button type="button" class="pill-btn" data-mode="tone">Tone</button>
        <button type="button" class="pill-btn" data-mode="high">Active HIGH</button>
        <button type="button" class="pill-btn" data-mode="low">Active LOW</button>
      </div>
      <div class="hw-sublabel">Tap a Pin to Test &amp; Save Buzzer</div>
      <div class="pin-grid" id="pinPills">
        <button type="button" class="pill-btn" data-pin="D1">D1</button>
        <button type="button" class="pill-btn" data-pin="D2">D2</button>
        <button type="button" class="pill-btn" data-pin="D3">D3</button>
        <button type="button" class="pill-btn" data-pin="D4">D4</button>
        <button type="button" class="pill-btn" data-pin="D7">D7</button>
        <button type="button" class="pill-btn" data-pin="D8">D8</button>
        <button type="button" class="pill-btn" data-pin="D0">D0</button>
      </div>
    </div>
  </section>

  <footer>Uptime: <span id="uptimeVal">--</span> &middot; NodeMCU ESP8266</footer>
</div>
<div class="toast" id="toast"></div>

<script>
const $ = id => document.getElementById(id);
let editingThresholds = false;
let toastTimer = null;
let pollTimer = null;
let scanningBuzzer = false;
let scanStepTimer = null;
let scanQueue = [];
let scanIdx = 0;
let lastScanPin = 'D1';
let lastScanMode = 'tone';
let lastDhtPin = 'None';

function showToast(msg) {
  const t = $('toast');
  t.textContent = msg;
  t.classList.add('show');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => t.classList.remove('show'), 2200);
}

function fmtUptime(s) {
  s = Math.max(0, Math.floor(Number(s) || 0));
  const d = Math.floor(s / 86400);
  const h = Math.floor((s % 86400) / 3600);
  const m = Math.floor((s % 3600) / 60);
  const sec = s % 60;
  return (d > 0 ? d + 'd ' : '') + h + 'h ' + m + 'm ' + sec + 's';
}

function updateWifiBars(rssi) {
  const bars = $('wifiBars').querySelectorAll('.bar');
  let level = 0;
  let cls = '';
  if (rssi >= -55) { level = 4; }
  else if (rssi >= -67) { level = 3; }
  else if (rssi >= -78) { level = 2; cls = 'warn'; }
  else if (rssi > -100) { level = 1; cls = 'weak'; }
  bars.forEach((b, i) => {
    b.className = 'bar' + (i < level ? ' on' + (cls ? ' ' + cls : '') : '');
  });
  $('wifiRssi').textContent = (typeof rssi === 'number' && rssi < 0) ? (rssi + ' dBm') : '-- dBm';
}

function applyData(d) {
  $('statusDot').classList.remove('offline');
  $('statusText').textContent = 'Online';
  updateWifiBars(d.wifiRssi);

  $('tempVal').textContent = (d.temperature === null || d.temperature === undefined) ? '--' : Number(d.temperature).toFixed(1);
  $('humVal').textContent  = (d.humidity === null || d.humidity === undefined) ? '--' : Number(d.humidity).toFixed(0);

  const gas = Number(d.gasLevel) || 0;
  const gLim = Number(d.gasThreshold) || 450;
  const pct = Math.min(100, Math.max(0, (gas / 1023) * 100));
  const limPct = Math.min(100, Math.max(0, (gLim / 1023) * 100));
  $('gasVal').textContent = gas;
  $('gasLimitLabel').textContent = gLim;
  $('gasFill').style.width = pct.toFixed(1) + '%';
  $('gasMarker').style.left = limPct.toFixed(1) + '%';

  const gBadge = $('gasBadge');
  const gCard = $('gasCard');
  const gFill = $('gasFill');
  const gIcon = $('gasIcon');
  if (d.gasAlert || gas >= gLim) {
    gBadge.textContent = 'Danger';
    gBadge.className = 'badge danger';
    gFill.style.background = 'linear-gradient(90deg,#f97316,#ef4444)';
    gIcon.style.background = 'rgba(239,68,68,.18)';
    gIcon.style.color = '#f87171';
    gCard.classList.add('alert');
  } else if (gas >= gLim * 0.7) {
    gBadge.textContent = 'Warning';
    gBadge.className = 'badge warn';
    gFill.style.background = 'linear-gradient(90deg,#22c55e,#f59e0b)';
    gIcon.style.background = 'rgba(245,158,11,.18)';
    gIcon.style.color = '#fbbf24';
    gCard.classList.remove('alert');
  } else {
    gBadge.textContent = 'Safe';
    gBadge.className = 'badge safe';
    gFill.style.background = 'linear-gradient(90deg,#22c55e,#4ade80)';
    gIcon.style.background = 'rgba(34,197,94,.14)';
    gIcon.style.color = '#4ade80';
    gCard.classList.remove('alert');
  }

  const dist = Number(d.distanceCm);
  const dLim = Number(d.distThreshold) || 80;
  $('distLimitLabel').textContent = dLim;
  if (isNaN(dist) || dist < 0) {
    $('distVal').textContent = 'Clear';
    $('distSub').textContent = 'Out of range (> 400 cm)';
  } else {
    $('distVal').innerHTML = dist.toFixed(1) + '<span class="unit">cm</span>';
    $('distSub').textContent = dist < dLim ? 'Object inside zone' : 'Zone clear';
  }

  const armed = !!d.securityArmed;
  const intruder = !!d.intruderAlert;
  $('armToggle').checked = armed;
  $('armText').textContent = armed ? 'Armed' : 'Disarmed';
  $('armText').className = 'arm-text' + (armed ? ' armed' : '');
  const sBadge = $('secBadge');
  if (intruder) {
    sBadge.textContent = 'Intruder!';
    sBadge.className = 'badge danger';
    $('secCard').classList.add('alert');
    $('intruderBanner').classList.add('show');
  } else if (armed) {
    sBadge.textContent = 'Armed';
    sBadge.className = 'badge safe';
    $('secCard').classList.remove('alert');
    $('intruderBanner').classList.remove('show');
  } else {
    sBadge.textContent = 'Disarmed';
    sBadge.className = 'badge neutral';
    $('secCard').classList.remove('alert');
    $('intruderBanner').classList.remove('show');
  }

  const muteBtn = $('muteBtn');
  const muteLbl = $('muteLabel');
  if (d.buzzerActive) {
    muteBtn.className = 'btn mute-hot';
    muteLbl.textContent = 'Mute Alarm!';
  } else if (d.alarmMuted) {
    muteBtn.className = 'btn muted';
    muteLbl.textContent = 'Alarm Muted';
  } else {
    muteBtn.className = 'btn';
    muteLbl.textContent = 'Mute Alarm';
  }

  if (!editingThresholds) {
    $('gasRange').value = gLim;
    $('gasRangeVal').textContent = gLim;
    $('distRange').value = dLim;
    $('distRangeVal').textContent = dLim;
  }

  const dhtLabel = d.dhtPin && d.dhtPin !== 'None' ? (d.dhtPin + ' (' + (d.dhtType || 'DHT11') + ')') : 'Not detected';
  lastDhtPin = d.dhtPin || 'None';
  $('hwInfo').textContent = 'Ultrasonic: D6/D5 \u00b7 Gas: A0 \u00b7 DHT: ' + dhtLabel;

  const activeMode = d.buzzerMode || 'tone';
  $('modePills').querySelectorAll('.pill-btn').forEach(btn => {
    btn.classList.toggle('active', btn.dataset.mode === activeMode);
  });

  const activePin = d.buzzerPin || 'D1';
  $('pinPills').querySelectorAll('.pill-btn').forEach(btn => {
    const isDht = d.dhtPin && d.dhtPin !== 'None' && btn.dataset.pin === d.dhtPin;
    btn.disabled = !!isDht;
    btn.classList.toggle('active', btn.dataset.pin === activePin);
  });

  $('uptimeVal').textContent = fmtUptime(d.uptime);
}

async function apiCall(url) {
  const ctrl = new AbortController();
  const tid = setTimeout(() => ctrl.abort(), 1800);
  try {
    const res = await fetch(url, { cache: 'no-store', signal: ctrl.signal });
    if (!res.ok) throw new Error('HTTP ' + res.status);
    const data = await res.json();
    applyData(data);
    return data;
  } finally {
    clearTimeout(tid);
  }
}

async function poll() {
  if (scanningBuzzer) return;
  try {
    await apiCall('/api/status');
  } catch (e) {
    $('statusDot').classList.add('offline');
    $('statusText').textContent = 'Offline';
  } finally {
    clearTimeout(pollTimer);
    if (!scanningBuzzer) {
      pollTimer = setTimeout(poll, 2000);
    }
  }
}

function stopBuzzerScan(msg) {
  scanningBuzzer = false;
  clearTimeout(scanStepTimer);
  $('scanBanner').classList.remove('show');
  $('scanBuzBtn').style.display = 'flex';
  if (msg) showToast(msg);
  clearTimeout(pollTimer);
  pollTimer = setTimeout(poll, 800);
}

async function runScanStep() {
  if (!scanningBuzzer) return;
  if (scanIdx >= scanQueue.length) {
    stopBuzzerScan('Scan finished — no pin selected');
    return;
  }
  const item = scanQueue[scanIdx++];
  lastScanPin = item.pin;
  lastScanMode = item.mode;
  const modeLabel = item.mode === 'high' ? 'Active HIGH' : (item.mode === 'low' ? 'Active LOW' : 'Tone');
  $('scanStatus').textContent = 'Testing ' + item.pin + ' (' + modeLabel + ')... Listen for a beep!';
  $('scanSub').textContent = 'Step ' + scanIdx + ' of ' + scanQueue.length + ' \u2014 tap green as soon as it beeps';
  $('heardBtn').textContent = 'I Heard It! Save ' + item.pin;
  try {
    await apiCall('/api/buzzer-config?pin=' + encodeURIComponent(item.pin) + '&mode=' + encodeURIComponent(item.mode) + '&test=1');
  } catch (err) {}
  if (scanningBuzzer) {
    scanStepTimer = setTimeout(runScanStep, 1100);
  }
}

$('armToggle').addEventListener('change', async (e) => {
  const val = e.target.checked ? '1' : '0';
  try {
    await apiCall('/api/security?armed=' + val);
    showToast(val === '1' ? 'Security Armed' : 'Security Disarmed');
  } catch (err) {
    e.target.checked = !e.target.checked;
    showToast('Failed to update security');
  }
});

$('testBtn').addEventListener('click', async () => {
  try {
    await apiCall('/api/buzzer?action=test');
    showToast('Testing buzzer...');
  } catch (err) {
    showToast('Buzzer test failed');
  }
});

$('muteBtn').addEventListener('click', async () => {
  try {
    await apiCall('/api/buzzer?action=mute');
    showToast('Alarm muted');
  } catch (err) {
    showToast('Failed to mute alarm');
  }
});

$('drawerToggle').addEventListener('click', () => {
  $('settingsDrawer').classList.toggle('open');
});

$('gasRange').addEventListener('input', (e) => {
  editingThresholds = true;
  $('gasRangeVal').textContent = e.target.value;
});

$('distRange').addEventListener('input', (e) => {
  editingThresholds = true;
  $('distRangeVal').textContent = e.target.value;
});

$('saveThreshBtn').addEventListener('click', async () => {
  const g = $('gasRange').value;
  const d = $('distRange').value;
  try {
    await apiCall('/api/threshold?gas=' + encodeURIComponent(g) + '&dist=' + encodeURIComponent(d));
    editingThresholds = false;
    showToast('Thresholds saved');
  } catch (err) {
    showToast('Failed to save thresholds');
  }
});

$('modePills').querySelectorAll('.pill-btn').forEach(btn => {
  btn.addEventListener('click', async () => {
    const mode = btn.dataset.mode;
    try {
      await apiCall('/api/buzzer-config?mode=' + encodeURIComponent(mode) + '&test=1');
      showToast('Mode ' + btn.textContent + ' — testing buzzer...');
    } catch (err) {
      showToast('Failed to set buzzer mode');
    }
  });
});

$('pinPills').querySelectorAll('.pill-btn').forEach(btn => {
  btn.addEventListener('click', async () => {
    const pin = btn.dataset.pin;
    try {
      await apiCall('/api/buzzer-config?pin=' + encodeURIComponent(pin) + '&test=1');
      showToast('Testing buzzer on ' + pin + '...');
    } catch (err) {
      showToast('Failed to switch buzzer pin');
    }
  });
});

$('scanBuzBtn').addEventListener('click', () => {
  const pins = ['D1','D2','D3','D4','D7','D8','D0'].filter(p => p !== lastDhtPin);
  const modes = ['tone','high','low'];
  scanQueue = [];
  modes.forEach(m => pins.forEach(p => scanQueue.push({ pin: p, mode: m })));
  scanIdx = 0;
  scanningBuzzer = true;
  clearTimeout(pollTimer);
  $('scanBuzBtn').style.display = 'none';
  $('scanBanner').classList.add('show');
  runScanStep();
});

$('heardBtn').addEventListener('click', () => {
  const mLabel = lastScanMode === 'high' ? 'Active HIGH' : (lastScanMode === 'low' ? 'Active LOW' : 'Tone');
  stopBuzzerScan('Buzzer saved on ' + lastScanPin + ' (' + mLabel + ')!');
});

$('stopScanBtn').addEventListener('click', () => {
  stopBuzzerScan('Buzzer scan stopped');
});

poll();
</script>
</body>
</html>
)rawliteral";

// ==================== HELPER FUNCTIONS ====================
const char* pinToLabel(uint8_t p) {
  if (p == D0) return "D0";
  if (p == D1) return "D1";
  if (p == D2) return "D2";
  if (p == D3) return "D3";
  if (p == D4) return "D4";
  if (p == D5) return "D5";
  if (p == D6) return "D6";
  if (p == D7) return "D7";
  if (p == D8) return "D8";
  return "?";
}

int findFreePinIndexByName(const String& name) {
  for (int i = 0; i < NUM_FREE_PINS; i++) {
    if (name.equalsIgnoreCase(FREE_PIN_NAMES[i])) return i;
  }
  return -1;
}

int findFreePinIndexByPin(uint8_t p) {
  for (int i = 0; i < NUM_FREE_PINS; i++) {
    if (FREE_PINS[i] == p) return i;
  }
  return -1;
}

const char* buzzerModeName(uint8_t m) {
  if (m == 1) return "high";
  if (m == 2) return "low";
  return "tone";
}

void setBuzzerOutput(bool on, unsigned int freqHz) {
  if (on) {
    if (buzzerMode == 0) {
      if (!buzzerOutputOn || buzzerActiveHz != freqHz) {
        tone(buzzerPin, freqHz);
        buzzerActiveHz = freqHz;
      }
    } else if (buzzerMode == 1) {
      digitalWrite(buzzerPin, HIGH);
    } else {
      digitalWrite(buzzerPin, LOW);
    }
    buzzerOutputOn = true;
  } else {
    if (buzzerMode == 0) {
      noTone(buzzerPin);
      buzzerActiveHz = 0;
      digitalWrite(buzzerPin, LOW);
    } else if (buzzerMode == 1) {
      digitalWrite(buzzerPin, LOW);
    } else {
      digitalWrite(buzzerPin, HIGH);
    }
    buzzerOutputOn = false;
  }
}

void saveBuzzerConfig() {
  int idx = findFreePinIndexByPin(buzzerPin);
  if (idx < 0) idx = 0;
  EEPROM.write(0, EEPROM_MAGIC_0);
  EEPROM.write(1, EEPROM_MAGIC_1);
  EEPROM.write(2, (uint8_t)idx);
  EEPROM.write(3, buzzerMode);
  EEPROM.commit();
}

void loadBuzzerConfig() {
  EEPROM.begin(EEPROM_SIZE);
  if (EEPROM.read(0) == EEPROM_MAGIC_0 && EEPROM.read(1) == EEPROM_MAGIC_1) {
    uint8_t idx = EEPROM.read(2);
    uint8_t mode = EEPROM.read(3);
    if (idx < NUM_FREE_PINS) {
      buzzerPin = FREE_PINS[idx];
    }
    if (mode <= 2) {
      buzzerMode = mode;
    }
    Serial.printf("[EEPROM] Loaded buzzer config: pin=%s, mode=%s\n",
                  pinToLabel(buzzerPin), buzzerModeName(buzzerMode));
  } else {
    Serial.printf("[EEPROM] Using default buzzer config: pin=%s, mode=%s\n",
                  pinToLabel(buzzerPin), buzzerModeName(buzzerMode));
  }
}

void applyBuzzerPin(uint8_t newPin, uint8_t newMode) {
  if (newPin != buzzerPin) {
    setBuzzerOutput(false, 0);
    noTone(buzzerPin);
    pinMode(buzzerPin, INPUT);
  }
  buzzerPin  = newPin;
  buzzerMode = newMode;
  pinMode(buzzerPin, OUTPUT);
  buzzerOutputOn = false;
  buzzerActiveHz = 0;
  setBuzzerOutput(false, 0);
}

bool scanDhtCandidates(uint8_t type, const char* typeName) {
  const uint8_t candidates[] = {D4, D2, D1, D3, D7, D8, D0};
  const int count = sizeof(candidates) / sizeof(candidates[0]);
  for (int i = 0; i < count; i++) {
    uint8_t pin = candidates[i];
    if (pin == TRIG_PIN || pin == ECHO_PIN) continue;

    DHT probe(pin, type);
    probe.begin();
    delay(250);

    // Single hardware read: force=true on temp, force=false on humidity to reuse cached sample
    float t = probe.readTemperature(false, true);
    float h = probe.readHumidity(false);
    if (!isnan(t) && !isnan(h) && h >= 0.0f && h <= 100.0f && t > -40.0f && t < 85.0f) {
      activeDhtPin   = pin;
      activeDhtType  = type;
      temperature    = t;
      humidity       = h;
      dhtValid       = true;
      dhtFoundOnBoot = true;
      Serial.printf("[DHT] Auto-detected %s on %s: T=%.1f C, H=%.1f %%\n",
                    typeName, pinToLabel(pin), t, h);
      return true;
    }
    pinMode(pin, INPUT);
    yield();
  }
  return false;
}

void autoDetectDht() {
  if (DHT_AUTO_DETECT) {
    Serial.println(F("[DHT] Auto-scanning free pins for DHT11/DHT22..."));
    if (!scanDhtCandidates(DHT11, "DHT11")) {
      delay(1000);
      if (!scanDhtCandidates(DHT22, "DHT22")) {
        activeDhtPin   = DHT_PIN;
        activeDhtType  = DHT_TYPE;
        dhtFoundOnBoot = false;
        Serial.println(F("[DHT] Not detected on any pin; defaulting to D4 (check DHT11 VCC/GND/DATA wiring)"));
      }
    }
  } else {
    activeDhtPin  = DHT_PIN;
    activeDhtType = DHT_TYPE;
  }

  dhtSensor = new DHT(activeDhtPin, activeDhtType);
  dhtSensor->begin();
  if (!dhtFoundOnBoot) {
    delay(200);
    float t = dhtSensor->readTemperature(false, false);
    float h = dhtSensor->readHumidity(false);
    if (!isnan(t) && !isnan(h)) {
      temperature    = t;
      humidity       = h;
      dhtValid       = true;
      dhtFoundOnBoot = true;
      Serial.printf("[DHT] Reading on default %s: T=%.1f C, H=%.1f %%\n",
                    pinToLabel(activeDhtPin), t, h);
    }
  }
}

void readDhtSensor() {
  if (!dhtSensor) return;
  float t = dhtSensor->readTemperature(false, false);
  float h = dhtSensor->readHumidity(false);
  if (!isnan(t) && !isnan(h)) {
    temperature = t;
    humidity    = h;
    dhtValid    = true;
  } else {
    dhtValid = false;
  }
}

void readGasSensor() {
  int raw = analogRead(MQ_PIN);
  gasSamples[gasSampleIndex] = raw;
  gasSampleIndex = (gasSampleIndex + 1) % 4;
  if (gasSampleIndex == 0) {
    gasBufferFilled = true;
  }

  int count = gasBufferFilled ? 4 : gasSampleIndex;
  if (count <= 0) count = 1;
  long sum = 0;
  for (int i = 0; i < count; i++) {
    sum += gasSamples[i];
  }
  gasLevel = (int)(sum / count);

  if (gasLevel >= gasThreshold) {
    gasAlert = true;
  } else if (gasLevel <= (gasThreshold - GAS_HYSTERESIS)) {
    gasAlert = false;
  }
}

void readUltrasonicSensor() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  unsigned long duration = pulseIn(ECHO_PIN, HIGH, ECHO_TIMEOUT_US);
  if (duration == 0) {
    distanceCm = -1.0f;
  } else {
    float cm = (duration * 0.0343f) / 2.0f;
    distanceCm = (cm > 400.0f) ? -1.0f : cm;
  }

  if (securityArmed) {
    if (distanceCm > 0.0f && distanceCm < (float)distThreshold) {
      intruderHits++;
      if (intruderHits >= INTRUDER_HIT_TARGET) {
        intruderAlert = true;
      }
    } else {
      intruderHits = 0;
    }
  } else {
    intruderAlert = false;
    intruderHits  = 0;
  }
}

void updateBuzzer() {
  unsigned long now = millis();

  // Auto-reset mute once all active alerts have cleared
  if (!gasAlert && !intruderAlert && alarmMuted) {
    alarmMuted = false;
  }

  // Priority 1: non-blocking 2-beep test sequence (220ms ON, 100ms OFF, 220ms ON)
  if (testBeepRunning) {
    unsigned long elapsed = now - testBeepStartMs;
    if (elapsed < 220UL) {
      setBuzzerOutput(true, 2200);
      buzzerActive = true;
    } else if (elapsed < 320UL) {
      setBuzzerOutput(false, 0);
      buzzerActive = true;
    } else if (elapsed < 540UL) {
      setBuzzerOutput(true, 2200);
      buzzerActive = true;
    } else {
      setBuzzerOutput(false, 0);
      buzzerActive    = false;
      testBeepRunning = false;
    }
    return;
  }

  // Priority 2: active alerts when not muted
  if ((gasAlert || intruderAlert) && !alarmMuted) {
    if (gasAlert) {
      // Fast urgent beep for gas/smoke
      bool on = ((now % 400UL) < 200UL);
      setBuzzerOutput(on, 2400);
      buzzerActive = true;
    } else {
      // Medium siren beep for intrusion
      bool on = ((now % 550UL) < 350UL);
      setBuzzerOutput(on, 1800);
      buzzerActive = true;
    }
    return;
  }

  // Otherwise silent
  setBuzzerOutput(false, 0);
  buzzerActive = false;
}

String buildStatusJson() {
  String json;
  json.reserve(380);
  json += F("{\"temperature\":");
  if (dhtValid && !isnan(temperature)) {
    json += String(temperature, 1);
  } else {
    json += F("null");
  }
  json += F(",\"humidity\":");
  if (dhtValid && !isnan(humidity)) {
    json += String(humidity, 1);
  } else {
    json += F("null");
  }
  json += F(",\"gasLevel\":");
  json += String(gasLevel);
  json += F(",\"gasAlert\":");
  json += (gasAlert ? F("true") : F("false"));
  json += F(",\"distanceCm\":");
  if (distanceCm < 0.0f) {
    json += F("-1");
  } else {
    json += String(distanceCm, 1);
  }
  json += F(",\"securityArmed\":");
  json += (securityArmed ? F("true") : F("false"));
  json += F(",\"intruderAlert\":");
  json += (intruderAlert ? F("true") : F("false"));
  json += F(",\"buzzerActive\":");
  json += (buzzerActive ? F("true") : F("false"));
  json += F(",\"wifiRssi\":");
  json += String(WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0);
  json += F(",\"uptime\":");
  json += String(millis() / 1000UL);
  json += F(",\"gasThreshold\":");
  json += String(gasThreshold);
  json += F(",\"distThreshold\":");
  json += String(distThreshold);
  json += F(",\"alarmMuted\":");
  json += (alarmMuted ? F("true") : F("false"));
  json += F(",\"dhtPin\":\"");
  json += ((dhtFoundOnBoot || dhtValid) ? pinToLabel(activeDhtPin) : "None");
  json += F("\",\"dhtType\":\"");
  json += (activeDhtType == DHT22 ? F("DHT22") : F("DHT11"));
  json += F("\",\"buzzerPin\":\"");
  json += pinToLabel(buzzerPin);
  json += F("\",\"buzzerMode\":\"");
  json += buzzerModeName(buzzerMode);
  json += F("\",\"localIp\":\"");
  if (WiFi.status() == WL_CONNECTED) {
    json += WiFi.localIP().toString();
  }
  json += F("\"}");
  return json;
}

void sendJsonResponse(int code, const String& body) {
  server.sendHeader(F("Cache-Control"), F("no-store"));
  server.sendHeader(F("Access-Control-Allow-Origin"), F("*"));
  server.send(code, F("application/json"), body);
}

// ==================== HTTP ROUTE HANDLERS ====================
void handleRoot() {
  server.sendHeader(F("Cache-Control"), F("no-cache"));
  server.send_P(200, "text/html; charset=utf-8", INDEX_HTML);
}

void handleStatus() {
  sendJsonResponse(200, buildStatusJson());
}

void handleSecurity() {
  if (server.hasArg("armed")) {
    String val = server.arg("armed");
    if (val == "1" || val == "true") {
      securityArmed = true;
      intruderAlert = false;
      intruderHits  = 0;
      alarmMuted    = false;
      Serial.println(F("[SECURITY] Armed"));
    } else if (val == "0" || val == "false") {
      securityArmed = false;
      intruderAlert = false;
      intruderHits  = 0;
      alarmMuted    = false;
      updateBuzzer();
      Serial.println(F("[SECURITY] Disarmed"));
    }
  }
  sendJsonResponse(200, buildStatusJson());
}

void handleBuzzer() {
  if (server.hasArg("action")) {
    String action = server.arg("action");
    if (action == "mute") {
      alarmMuted      = true;
      testBeepRunning = false;
      setBuzzerOutput(false, 0);
      buzzerActive = false;
      Serial.println(F("[BUZZER] Muted"));
    } else if (action == "test") {
      testBeepRunning = true;
      testBeepStartMs = millis();
      updateBuzzer();
      Serial.println(F("[BUZZER] Test beep started"));
    }
  }
  sendJsonResponse(200, buildStatusJson());
}

void handleThreshold() {
  bool updated = false;
  if (server.hasArg("gas")) {
    int g = server.arg("gas").toInt();
    gasThreshold = constrain(g, GAS_MIN_THRESHOLD, GAS_MAX_THRESHOLD);
    gasAlert = (gasLevel >= gasThreshold);
    updated = true;
  }
  if (server.hasArg("dist")) {
    int d = server.arg("dist").toInt();
    distThreshold = constrain(d, DIST_MIN_THRESHOLD, DIST_MAX_THRESHOLD);
    if (!securityArmed) {
      intruderAlert = false;
      intruderHits  = 0;
    }
    updated = true;
  }
  if (updated) {
    Serial.printf("[THRESHOLD] Gas=%d, Dist=%d cm\n", gasThreshold, distThreshold);
    updateBuzzer();
  }
  sendJsonResponse(200, buildStatusJson());
}

void handleBuzzerConfig() {
  uint8_t newPin  = buzzerPin;
  uint8_t newMode = buzzerMode;
  bool changed    = false;

  if (server.hasArg("pin")) {
    String pName = server.arg("pin");
    int idx = findFreePinIndexByName(pName);
    if (idx < 0) {
      sendJsonResponse(400, F("{\"error\":\"Invalid or reserved pin\"}"));
      return;
    }
    uint8_t candidate = FREE_PINS[idx];
    if (dhtFoundOnBoot && candidate == activeDhtPin) {
      sendJsonResponse(400, F("{\"error\":\"Pin is in use by DHT sensor\"}"));
      return;
    }
    if (candidate != buzzerPin) {
      newPin  = candidate;
      changed = true;
    }
  }

  if (server.hasArg("mode")) {
    String m = server.arg("mode");
    if (m == "tone") {
      if (buzzerMode != 0) { newMode = 0; changed = true; }
    } else if (m == "high") {
      if (buzzerMode != 1) { newMode = 1; changed = true; }
    } else if (m == "low") {
      if (buzzerMode != 2) { newMode = 2; changed = true; }
    } else {
      sendJsonResponse(400, F("{\"error\":\"Invalid buzzer mode\"}"));
      return;
    }
  }

  if (changed) {
    applyBuzzerPin(newPin, newMode);
    saveBuzzerConfig();
    Serial.printf("[BUZZER CFG] Saved pin=%s, mode=%s\n",
                  pinToLabel(buzzerPin), buzzerModeName(buzzerMode));
  }

  if (server.hasArg("test") && (server.arg("test") == "1" || server.arg("test") == "true")) {
    alarmMuted      = false;
    testBeepRunning = true;
    testBeepStartMs = millis();
    updateBuzzer();
    Serial.printf("[BUZZER] Testing pin=%s, mode=%s\n",
                  pinToLabel(buzzerPin), buzzerModeName(buzzerMode));
  }

  sendJsonResponse(200, buildStatusJson());
}

void handleNotFound() {
  sendJsonResponse(404, F("{\"error\":\"Not found\"}"));
}

// ==================== WIFI & MDNS ====================
void startMdnsIfReady() {
  if (!mdnsStarted && WiFi.status() == WL_CONNECTED) {
    if (MDNS.begin(MDNS_HOSTNAME)) {
      MDNS.addService("http", "tcp", 80);
      mdnsStarted = true;
      Serial.print(F("mDNS URL: http://"));
      Serial.print(MDNS_HOSTNAME);
      Serial.println(F(".local"));
    } else {
      Serial.println(F("[mDNS] Failed to start responder"));
    }
  }
}

void connectWiFiInitial() {
  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.hostname(MDNS_HOSTNAME);

  Serial.println();
  Serial.println(F("========================================"));
  Serial.println(F("  Smart Room IoT - NodeMCU ESP8266"));
  Serial.println(F("========================================"));
  Serial.print(F("Connecting to Wi-Fi: "));
  Serial.println(WIFI_SSID);

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  unsigned long startMs = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - startMs) < 12000UL) {
    delay(400);
    Serial.print('.');
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    wasConnected = true;
    Serial.println(F("WiFi Connected!"));
    Serial.print(F("Local IP: http://"));
    Serial.println(WiFi.localIP());
    startMdnsIfReady();
    Serial.print(F("WiFi RSSI: "));
    Serial.print(WiFi.RSSI());
    Serial.println(F(" dBm"));
  } else {
    Serial.print(F("[WiFi] Initial connect timed out. Status code: "));
    Serial.println(WiFi.status());

    WiFi.disconnect();
    delay(150);
    Serial.println(F("[WiFi] Scanning visible 2.4 GHz networks..."));
    int n = WiFi.scanNetworks();
    String targetTrimmed = String(WIFI_SSID);
    targetTrimmed.trim();
    String matchedSsid = "";

    if (n <= 0) {
      Serial.println(F("[WiFi] No 2.4 GHz networks found."));
    } else {
      Serial.printf("[WiFi] Found %d network(s):\n", n);
      for (int i = 0; i < n; i++) {
        String s = WiFi.SSID(i);
        Serial.printf("  %d: \"%s\" (%d dBm, Ch %d)\n", i, s.c_str(), WiFi.RSSI(i), WiFi.channel(i));
        String sTrimmed = s;
        sTrimmed.trim();
        if (matchedSsid.length() == 0 && sTrimmed.equalsIgnoreCase(targetTrimmed)) {
          matchedSsid = s;
        }
      }
    }
    WiFi.scanDelete();

    if (matchedSsid.length() > 0) {
      Serial.print(F("[WiFi] Found case-insensitive SSID match: \""));
      Serial.print(matchedSsid);
      Serial.println(F("\". Retrying..."));
      WiFi.begin(matchedSsid.c_str(), WIFI_PASSWORD);
      unsigned long retryStart = millis();
      while (WiFi.status() != WL_CONNECTED && (millis() - retryStart) < 15000UL) {
        delay(400);
        Serial.print('.');
      }
      Serial.println();
      if (WiFi.status() == WL_CONNECTED) {
        wasConnected = true;
        Serial.println(F("WiFi Connected!"));
        Serial.print(F("Local IP: http://"));
        Serial.println(WiFi.localIP());
        startMdnsIfReady();
        Serial.print(F("WiFi RSSI: "));
        Serial.print(WiFi.RSSI());
        Serial.println(F(" dBm"));
      } else {
        wasConnected = false;
        Serial.print(F("[WiFi] Retry failed. Status code: "));
        Serial.println(WiFi.status());
        Serial.println(F("[WiFi] Will keep retrying in background..."));
      }
    } else {
      wasConnected = false;
      WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
      Serial.println(F("[WiFi] Will keep retrying in background..."));
    }
  }
}

void maintainWiFi() {
  bool connected = (WiFi.status() == WL_CONNECTED);
  if (connected && !wasConnected) {
    wasConnected = true;
    Serial.println(F("[WiFi] Reconnected!"));
    Serial.print(F("Local IP: http://"));
    Serial.println(WiFi.localIP());
    startMdnsIfReady();
  } else if (!connected && wasConnected) {
    wasConnected = false;
    Serial.println(F("[WiFi] Connection lost. Reconnecting..."));
  } else if (!connected) {
    WiFi.reconnect();
  }
}

void applyCloudCmd(const String& resp) {
  int cmdPos = resp.indexOf("\"cmd\":{");
  if (cmdPos < 0) return;
  String cmd = resp.substring(cmdPos);

  bool buzChanged = false;
  uint8_t newPin  = buzzerPin;
  uint8_t newMode = buzzerMode;

  int pinPos = cmd.indexOf("\"buzzerPin\":\"");
  if (pinPos >= 0) {
    int start = pinPos + 13;
    int end = cmd.indexOf('"', start);
    if (end > start) {
      int idx = findFreePinIndexByName(cmd.substring(start, end));
      if (idx >= 0) {
        uint8_t cand = FREE_PINS[idx];
        if (!(dhtFoundOnBoot && cand == activeDhtPin) && cand != buzzerPin) {
          newPin = cand;
          buzChanged = true;
        }
      }
    }
  }

  int modePos = cmd.indexOf("\"buzzerMode\":\"");
  if (modePos >= 0) {
    int start = modePos + 14;
    int end = cmd.indexOf('"', start);
    if (end > start) {
      String m = cmd.substring(start, end);
      uint8_t pm = buzzerMode;
      if (m == "tone") pm = 0;
      else if (m == "high") pm = 1;
      else if (m == "low") pm = 2;
      if (pm != buzzerMode) {
        newMode = pm;
        buzChanged = true;
      }
    }
  }

  if (buzChanged) {
    applyBuzzerPin(newPin, newMode);
    saveBuzzerConfig();
    Serial.printf("[CLOUD CMD] Buzzer pin=%s, mode=%s\n",
                  pinToLabel(buzzerPin), buzzerModeName(buzzerMode));
  }

  int armedTrue = cmd.indexOf("\"armed\":true");
  int armedFalse = cmd.indexOf("\"armed\":false");
  if (armedTrue >= 0) {
    securityArmed = true;
    intruderAlert = false;
    intruderHits  = 0;
    alarmMuted    = false;
    Serial.println(F("[CLOUD CMD] Security Armed"));
  } else if (armedFalse >= 0) {
    securityArmed = false;
    intruderAlert = false;
    intruderHits  = 0;
    alarmMuted    = false;
    Serial.println(F("[CLOUD CMD] Security Disarmed"));
  }

  int gasPos = cmd.indexOf("\"gasThreshold\":");
  if (gasPos >= 0) {
    int g = cmd.substring(gasPos + 15).toInt();
    if (g >= GAS_MIN_THRESHOLD && g <= GAS_MAX_THRESHOLD) {
      gasThreshold = g;
      gasAlert = (gasLevel >= gasThreshold);
      Serial.printf("[CLOUD CMD] Gas threshold=%d\n", gasThreshold);
    }
  }

  int distPos = cmd.indexOf("\"distThreshold\":");
  if (distPos >= 0) {
    int d = cmd.substring(distPos + 16).toInt();
    if (d >= DIST_MIN_THRESHOLD && d <= DIST_MAX_THRESHOLD) {
      distThreshold = d;
      Serial.printf("[CLOUD CMD] Dist threshold=%d cm\n", distThreshold);
    }
  }

  if (cmd.indexOf("\"buzzerAction\":\"mute\"") >= 0) {
    alarmMuted      = true;
    testBeepRunning = false;
    setBuzzerOutput(false, 0);
    buzzerActive = false;
    Serial.println(F("[CLOUD CMD] Buzzer muted"));
  } else if (cmd.indexOf("\"buzzerAction\":\"test\"") >= 0) {
    alarmMuted      = false;
    testBeepRunning = true;
    testBeepStartMs = millis();
    Serial.println(F("[CLOUD CMD] Buzzer test started"));
  }

  updateBuzzer();
}

void syncCloudTelemetry() {
  if (WiFi.status() != WL_CONNECTED) return;

  HTTPClient http;
  http.setReuse(true);
  http.setTimeout(2500);

  if (!http.begin(cloudClient, CLOUD_TELEMETRY_URL)) {
    Serial.println(F("[CLOUD] http.begin() failed"));
    return;
  }

  http.addHeader(F("Content-Type"), F("application/json"));
  String payload = buildStatusJson();
  int code = http.POST(payload);

  if (code == 200) {
    String resp = http.getString();
    if (!cloudSyncLoggedOk) {
      cloudSyncLoggedOk = true;
      Serial.printf("[CLOUD] Sync OK (200) -> %s (heap=%u)\n",
                    CLOUD_TELEMETRY_URL, ESP.getFreeHeap());
    }
    applyCloudCmd(resp);
  } else {
    cloudSyncLoggedOk = false;
    Serial.printf("[CLOUD] Sync error %d (%s), heap=%u\n",
                  code, http.errorToString(code).c_str(), ESP.getFreeHeap());
  }

  http.end();
}

// ==================== SETUP & LOOP ====================
void setup() {
  Serial.begin(115200);
  delay(1500); // Allow DHT11 >1s power-up stabilization

  pinMode(TRIG_PIN, OUTPUT);
  digitalWrite(TRIG_PIN, LOW);
  pinMode(ECHO_PIN, INPUT);

  loadBuzzerConfig();
  autoDetectDht();

  // Avoid driving the DHT data pin if buzzer config collides with detected DHT
  if (dhtFoundOnBoot && buzzerPin == activeDhtPin) {
    const uint8_t fallbackOrder[] = {D1, D2, D7, D8, D3, D0};
    for (int i = 0; i < (int)(sizeof(fallbackOrder) / sizeof(fallbackOrder[0])); i++) {
      if (fallbackOrder[i] != activeDhtPin) {
        buzzerPin = fallbackOrder[i];
        Serial.printf("[BUZZER CFG] Avoided DHT conflict; moved buzzer to %s\n", pinToLabel(buzzerPin));
        break;
      }
    }
  }
  applyBuzzerPin(buzzerPin, buzzerMode);

  readGasSensor();
  readUltrasonicSensor();
  Serial.printf("[INIT] Gas=%d, Distance=%.1f cm (TRIG=D6, ECHO=D5)\n", gasLevel, distanceCm);

  connectWiFiInitial();

  cloudClient.setInsecure();
  cloudClient.setBufferSizes(4096, 1024);

  server.on("/", handleRoot);
  server.on("/api/status", handleStatus);
  server.on("/api/security", handleSecurity);
  server.on("/api/buzzer", handleBuzzer);
  server.on("/api/buzzer-config", handleBuzzerConfig);
  server.on("/api/threshold", handleThreshold);
  server.onNotFound(handleNotFound);
  server.begin();
  Serial.println(F("[HTTP] Server started on port 80"));
  Serial.println(F("========================================"));
}

void loop() {
  server.handleClient();
  if (mdnsStarted) {
    MDNS.update();
  }

  unsigned long now = millis();

  if (now - lastGasMs >= GAS_INTERVAL_MS) {
    lastGasMs = now;
    readGasSensor();
  }

  if (now - lastDistMs >= DIST_INTERVAL_MS) {
    lastDistMs = now;
    readUltrasonicSensor();
  }

  if (now - lastDhtMs >= DHT_INTERVAL_MS) {
    lastDhtMs = now;
    readDhtSensor();
  }

  if (now - lastWifiCheckMs >= WIFI_CHECK_MS) {
    lastWifiCheckMs = now;
    maintainWiFi();
  }

  if (now - lastCloudSyncMs >= CLOUD_SYNC_INTERVAL_MS) {
    lastCloudSyncMs = now;
    syncCloudTelemetry();
  }

  updateBuzzer();
}
