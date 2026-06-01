/*
 * ╔══════════════════════════════════════════════════════╗
 *  Smart Energy Meter v6.2 — Precision Phase Calibration
 *
 *  NEW in v6.2:
 *    • Bidirectional Phase Shift (supports negative shifts)
 *    • 3-Stage Precision Sweep (Coarse -> Medium -> Fine)
 *    • Noise Averaging (takes multiple reads per step)
 *    • Expanded search range (-1000 to +2000)
 *    • Hardware diagnostic warnings in Serial Monitor
 * ╚══════════════════════════════════════════════════════╝
 */

#include <WiFi.h>
#include <WebServer.h>
#include <WiFiManager.h>
#include <Preferences.h>  // For saving calibration to flash

// ─────────────────────────────────────────
//  Measurement result struct
// ─────────────────────────────────────────
struct Measurement {
  float Vrms;
  float Irms;
  float realPower;      // Watts
  float apparentPower;  // VA
  float reactivePower;  // VAR
  float powerFactor;
};

// ─────────────────────────────────────────
//  Pins
// ─────────────────────────────────────────
#define SCT_PIN         34
#define ZMPT_PIN        35
#define RESET_BTN_PIN    0     // BOOT button

// ─────────────────────────────────────────
//  Sampling
// ─────────────────────────────────────────
#define SAMPLES       3000

// ─────────────────────────────────────────
//  Phase correction (Now a variable, loaded from flash)
// ─────────────────────────────────────────
int phaseShift = 100; 

// ─────────────────────────────────────────
//  Calibration constants
// ─────────────────────────────────────────
float VCAL = (1180.0 * 1.385) * 0.447;
float ICAL = 25.5;

// ─────────────────────────────────────────
//  Offsets (computed at boot, no-load)
// ─────────────────────────────────────────
float voltageOffset = 2048;
float currentOffset = 2048;

// ─────────────────────────────────────────
//  Smoothing (EMA)
// ─────────────────────────────────────────
float alpha        = 0.5;
float smoothV      = 0;
float smoothI      = 0;
float smoothP      = 0;
float smoothPF     = 0;
float smoothVA     = 0;

// ─────────────────────────────────────────
//  Energy accumulation
// ─────────────────────────────────────────
float         energyWh = 0;
unsigned long lastTime = 0;

// ─────────────────────────────────────────
//  Noise floor
// ─────────────────────────────────────────
#define CURRENT_NOISE_FLOOR  0.50f

// ─────────────────────────────────────────
//  Web server & Flash Storage
// ─────────────────────────────────────────
WebServer server(80);
Preferences preferences;
bool doCalibration = false; // Flag to trigger calibration loop

// ─────────────────────────────────────────
//  Sample buffers
// ─────────────────────────────────────────
float vBuf[SAMPLES];
float iBuf[SAMPLES];

// ════════════════════════════════════════
//  Offset calibration  (no-load required)
// ════════════════════════════════════════
void calibrateOffsets() {
  Serial.println("\n[CAL] Keep NO LOAD — calibrating DC offsets...");
  double vSum = 0, iSum = 0;
  const int N = 3000;
  for (int i = 0; i < N; i++) {
    vSum += analogReadMilliVolts(ZMPT_PIN);
    iSum += analogReadMilliVolts(SCT_PIN);
  }
  voltageOffset = vSum / N;
  currentOffset = iSum / N;
  Serial.printf("[CAL] V offset: %.2f mV  |  I offset: %.2f mV\n",
                voltageOffset, currentOffset);
  Serial.println("[CAL] Done.\n");
}

// ════════════════════════════════════════
//  Core measurement
// ════════════════════════════════════════
Measurement measure() {
  for (int i = 0; i < SAMPLES; i++) {
    vBuf[i] = (float)analogReadMilliVolts(ZMPT_PIN) - voltageOffset;
    iBuf[i] = (float)analogReadMilliVolts(SCT_PIN)  - currentOffset;
  }

  double sumV2 = 0, sumI2 = 0, sumP = 0;
  
  // Support negative phase shifts (shift I instead of V)
  int shiftV = 0;
  int shiftI = 0;
  if (phaseShift >= 0) {
    shiftV = phaseShift;
  } else {
    shiftI = -phaseShift;
  }
  
  int usable = SAMPLES - max(shiftV, shiftI);
  if (usable <= 0) usable = 1; // Failsafe

  for (int i = 0; i < usable; i++) {
    float vs = vBuf[i + shiftV];
    float ic = iBuf[i + shiftI];

    sumV2 += (double)vs * vs;
    sumI2 += (double)ic * ic;
    sumP  += (double)vs * ic;
  }

  float Vrms      = sqrt(sumV2 / usable) / 1000.0f * VCAL;
  float Irms      = sqrt(sumI2 / usable) / 1000.0f * ICAL;
  float realPower = (float)(sumP / usable) / 1000000.0f * VCAL * ICAL;

  if (Irms < CURRENT_NOISE_FLOOR) {
    Irms      = 0;
    realPower = 0;
  }
  if (realPower < 0) realPower = 0;

  float apparentPower = Vrms * Irms;
  float reactivePower = sqrt(max(0.0f, apparentPower * apparentPower - realPower * realPower));
  float powerFactor   = (apparentPower > 1.0f)
                        ? constrain(realPower / apparentPower, 0.0f, 1.0f)
                        : 0.0f;

  return {Vrms, Irms, realPower, apparentPower, reactivePower, powerFactor};
}

// ════════════════════════════════════════
//  Auto-Calibration Routine (Advanced)
// ════════════════════════════════════════
void calibratePhaseShift() {
  Serial.println("\n[CAL] ========================================");
  Serial.println("[CAL] Starting Advanced Phase Shift Calibration");
  Serial.println("[CAL] Ensure PURE RESISTIVE load is connected!");
  Serial.println("[CAL] (e.g., Kettle, Heater, Iron, Incandescent bulb)");
  Serial.println("[CAL] ========================================\n");
  delay(2000);

  int originalShift = phaseShift;
  int bestShift = phaseShift;
  float bestPF = -1.0;

  // --- STAGE 1: COARSE SWEEP ---
  Serial.println("[CAL] Stage 1: Coarse sweep (-1000 to 2000, step 50)...");
  for (int shift = -1000; shift <= 2000; shift += 50) {
    phaseShift = shift;
    float sumPF = 0;
    for(int k=0; k<3; k++) { // Average 3 readings to reduce noise
       Measurement m = measure();
       sumPF += m.powerFactor;
       yield();
    }
    float avgPF = sumPF / 3.0;
    
    if (avgPF > bestPF) {
      bestPF = avgPF;
      bestShift = shift;
    }
    Serial.printf("  Shift: %5d | Avg PF: %.3f\n", shift, avgPF);
  }
  Serial.printf("\n[CAL] Stage 1 Best: Shift %d (PF: %.3f)\n\n", bestShift, bestPF);

  // --- STAGE 2: MEDIUM SWEEP ---
  Serial.println("[CAL] Stage 2: Medium sweep (±50 around best, step 5)...");
  int startShift = max(-1000, bestShift - 50);
  int endShift = min(2000, bestShift + 50);
  
  for (int shift = startShift; shift <= endShift; shift += 5) {
    phaseShift = shift;
    float sumPF = 0;
    for(int k=0; k<3; k++) {
       Measurement m = measure();
       sumPF += m.powerFactor;
       yield();
    }
    float avgPF = sumPF / 3.0;
    
    if (avgPF > bestPF) {
      bestPF = avgPF;
      bestShift = shift;
    }
    Serial.printf("  Shift: %5d | Avg PF: %.3f\n", shift, avgPF);
  }
  Serial.printf("\n[CAL] Stage 2 Best: Shift %d (PF: %.3f)\n\n", bestShift, bestPF);

  // --- STAGE 3: FINE SWEEP ---
  Serial.println("[CAL] Stage 3: Fine sweep (±10 around best, step 1)...");
  startShift = max(-1000, bestShift - 10);
  endShift = min(2000, bestShift + 10);
  
  for (int shift = startShift; shift <= endShift; shift++) {
    phaseShift = shift;
    float sumPF = 0;
    for(int k=0; k<5; k++) { // More samples for ultimate precision
       Measurement m = measure();
       sumPF += m.powerFactor;
       yield();
    }
    float avgPF = sumPF / 5.0;
    
    if (avgPF > bestPF) {
      bestPF = avgPF;
      bestShift = shift;
    }
    Serial.printf("  Shift: %5d | Avg PF: %.3f\n", shift, avgPF);
  }

  // Safety Check
  if (bestPF < 0.5) {
    Serial.println("\n[CAL] WARNING: Max PF detected was very low (< 0.5).");
    Serial.println("[CAL] Was a resistive load connected? Calibration aborted.");
    phaseShift = originalShift;
    return;
  }

  phaseShift = bestShift;
  Serial.printf("\n[CAL] ========================================\n");
  Serial.printf("[CAL] COMPLETE! Best PHASE_SHIFT: %d (PF: %.3f)\n", phaseShift, bestPF);
  
  if (bestPF < 0.95) {
      Serial.println("[CAL] NOTE: Max PF is below 0.95.");
      Serial.println("[CAL] If this is the absolute best PF, it means:");
      Serial.println("   1. The load is NOT purely resistive (e.g. electronics, motors).");
      Serial.println("   2. High harmonic distortion in the grid or ZMPT101B module.");
      Serial.println("   3. The ZMPT101B trimmer pot needs physical adjustment.");
  }
  Serial.println("[CAL] ========================================\n");

  // Save to flash
  preferences.begin("energy-meter", false);
  preferences.putInt("phaseShift", phaseShift);
  preferences.putBool("calibrated", true);
  preferences.end();
  Serial.println("[CAL] Saved to flash.");
}

// ════════════════════════════════════════
//  HTTP Routes
// ════════════════════════════════════════
void handleData() {
  bool loadOn = (smoothI > CURRENT_NOISE_FLOOR);
  String json = "{";
  json += "\"voltage\":"   + String(smoothV,  1) + ",";
  json += "\"current\":"   + String(smoothI,  3) + ",";
  json += "\"power\":"     + String(smoothP,  1) + ",";
  json += "\"va\":"        + String(smoothVA, 1) + ",";
  json += "\"pf\":"        + String(smoothPF, 3) + ",";
  json += "\"energy\":"    + String(energyWh / 1000.0, 5) + ",";
  json += "\"load\":"      + String(loadOn ? "true" : "false");
  json += "}";
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", json);
}

void handleReset() {
  server.send(200, "text/plain", "WiFi credentials erased. Restarting into setup mode in 3 seconds.");
  delay(3000);
  WiFiManager wm;
  wm.resetSettings();
  preferences.begin("energy-meter", false);
  preferences.clear(); // Also wipe calibration
  preferences.end();
  ESP.restart();
}

void handleCalibrate() {
  doCalibration = true; // Trigger in loop so we don't block HTTP thread
  server.send(200, "text/html", 
    "<html><body style='background:#0a0c10;color:#e2e8f0;font-family:sans-serif;text-align:center;padding:50px;'>"
    "<h2>⚡ Calibration Started!</h2>"
    "<p>Please ensure a pure resistive load (heater/iron) is connected.</p>"
    "<p>Check Serial Monitor for progress. The page will refresh in 15 seconds.</p>"
    "<script>setTimeout(function(){ window.location='/'; }, 15000);</script>"
    "</body></html>");
}

void handleRoot() {
  String html = R"rawhtml(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8"/>
<meta name="viewport" content="width=device-width,initial-scale=1"/>
<title>Smart Energy Meter</title>
<style>
  @import url('https://fonts.googleapis.com/css2?family=Share+Tech+Mono&family=Barlow:wght@300;600;800&display=swap');
  :root{
    --bg:#0a0c10;--panel:#10141c;--border:#1e2535;
    --amber:#f5a623;--green:#39ff80;--red:#ff3d3d;--blue:#38bdf8;
    --purple:#a78bfa;--dim:#4a5568;--text:#e2e8f0;
  }
  *{box-sizing:border-box;margin:0;padding:0}
  body{
    background:var(--bg);color:var(--text);
    font-family:'Barlow',sans-serif;
    min-height:100vh;display:flex;flex-direction:column;
    align-items:center;padding:24px 16px 40px;
  }
  body::before{
    content:'';position:fixed;inset:0;
    background:repeating-linear-gradient(0deg,transparent,transparent 2px,
      rgba(0,0,0,.18) 2px,rgba(0,0,0,.18) 4px);
    pointer-events:none;z-index:999;
  }
  header{
    width:100%;max-width:760px;
    display:flex;align-items:center;justify-content:space-between;
    border-bottom:1px solid var(--border);
    padding-bottom:14px;margin-bottom:28px;
  }
  header h1{font-size:1.05rem;font-weight:800;letter-spacing:.18em;
    text-transform:uppercase;color:var(--amber);}
  .badge{font-family:'Share Tech Mono',monospace;font-size:.7rem;
    padding:4px 10px;border-radius:999px;border:1px solid;transition:all .3s;}
  .badge.ok {color:var(--green);border-color:var(--green);
    box-shadow:0 0 8px rgba(57,255,128,.3)}
  .badge.err{color:var(--red);border-color:var(--red);}

  .grid{width:100%;max-width:760px;display:grid;
    grid-template-columns:1fr 1fr 1fr;gap:12px;}

  .card{background:var(--panel);border:1px solid var(--border);
    border-radius:10px;padding:18px 20px;position:relative;
    overflow:hidden;transition:border-color .3s;}
  .card:hover{border-color:var(--amber)}
  .card::before{content:'';position:absolute;left:0;top:0;bottom:0;
    width:3px;background:var(--amber);border-radius:2px 0 0 2px;}
  .card.green-acc::before {background:var(--green)}
  .card.blue-acc::before  {background:var(--blue)}
  .card.purple-acc::before{background:var(--purple)}
  .card.red-acc::before   {background:var(--red)}
  .card.wide{grid-column:span 3}
  .card.wide2{grid-column:span 2}

  .card-label{font-size:.6rem;font-weight:600;letter-spacing:.2em;
    text-transform:uppercase;color:var(--dim);margin-bottom:5px;}
  .card-value{font-family:'Share Tech Mono',monospace;
    font-size:1.9rem;color:var(--amber);transition:color .3s;line-height:1;}
  .card-value.green {color:var(--green)}
  .card-value.blue  {color:var(--blue)}
  .card-value.purple{color:var(--purple)}
  .card-unit{font-family:'Share Tech Mono',monospace;
    font-size:.75rem;color:var(--dim);margin-left:3px;}

  #pf-bar-wrap{margin-top:10px;height:4px;background:var(--border);border-radius:2px;}
  #pf-bar{height:4px;border-radius:2px;background:var(--green);
    width:0%;transition:width .6s,background .6s;}

  #load-card{display:flex;align-items:center;gap:16px;padding:16px 20px;}
  #load-dot{width:16px;height:16px;border-radius:50%;background:var(--dim);
    transition:background .3s,box-shadow .3s;flex-shrink:0;}
  #load-dot.on{background:var(--green);box-shadow:0 0 12px rgba(57,255,128,.6)}
  #load-text{font-size:.95rem;font-weight:600;letter-spacing:.05em;
    color:var(--dim);transition:color .3s;}
  #load-text.on{color:var(--green)}

  #chart-wrap{grid-column:span 3;padding:18px 20px 12px}
  #chart-wrap .card-label{margin-bottom:8px}
  canvas#sparkline{width:100%;height:65px;display:block}

  footer{margin-top:24px;font-family:'Share Tech Mono',monospace;
    font-size:.6rem;color:var(--dim);letter-spacing:.1em;text-align:center;}
  #last-update{color:var(--amber)}
  
  #action-links { display:flex; gap:12px; margin-top:24px; flex-wrap:wrap; justify-content:center; }
  .action-btn {
    font-family:'Share Tech Mono',monospace; font-size:.65rem; color:var(--dim);
    text-decoration:none; border:1px solid var(--border); padding:8px 16px;
    border-radius:6px; transition:color .2s,border-color .2s, background .2s; letter-spacing:.05em;
  }
  .action-btn:hover{color:var(--amber);border-color:var(--amber);}
  .action-btn.warn:hover{color:var(--red);border-color:var(--red);}

  @media(max-width:540px){
    .grid{grid-template-columns:1fr 1fr;}
    .card.wide{grid-column:span 2}
    .card.wide2{grid-column:span 2}
    #chart-wrap{grid-column:span 2}
  }
</style>
</head>
<body>

<header>
  <h1>⚡ Smart Energy Meter</h1>
  <span id="status-badge" class="badge ok">LIVE</span>
</header>

<div class="grid">
  <div class="card">
    <div class="card-label">Voltage RMS</div>
    <span class="card-value" id="val-v">—</span>
    <span class="card-unit">V</span>
  </div>
  <div class="card">
    <div class="card-label">Current RMS</div>
    <span class="card-value" id="val-i">—</span>
    <span class="card-unit">A</span>
  </div>
  <div class="card green-acc">
    <div class="card-label">Real Power</div>
    <span class="card-value green" id="val-p">—</span>
    <span class="card-unit">W</span>
  </div>
  <div class="card blue-acc">
    <div class="card-label">Apparent Power</div>
    <span class="card-value blue" id="val-va">—</span>
    <span class="card-unit">VA</span>
  </div>
  <div class="card purple-acc">
    <div class="card-label">Power Factor</div>
    <span class="card-value purple" id="val-pf">—</span>
    <div id="pf-bar-wrap"><div id="pf-bar"></div></div>
  </div>
  <div class="card green-acc">
    <div class="card-label">Energy Consumed</div>
    <span class="card-value green" id="val-e">—</span>
    <span class="card-unit">kWh</span>
  </div>
  <div class="card wide" id="load-card">
    <div id="load-dot"></div>
    <div id="load-text">CHECKING…</div>
  </div>
  <div class="card wide" id="chart-wrap">
    <div class="card-label">Real Power History (last 60 s)</div>
    <canvas id="sparkline"></canvas>
  </div>
</div>

<div id="action-links">
  <a class="action-btn" href="/calibrate"
     onclick="return confirm('Start Advanced Phase Shift Auto-Calibration?\n\nEnsure a pure resistive load (like a heater or iron) is plugged in!')">
    ⚡ Auto-Calibrate Phase
  </a>
  <a class="action-btn warn" href="/reset"
     onclick="return confirm('Erase saved WiFi and restart into setup mode?')">
    ⚙ Reset WiFi
  </a>
</div>

<footer>
  Auto-refresh every 1 s &nbsp;|&nbsp; Last update: <span id="last-update">—</span>
</footer>

<script>
const MAX_PTS = 60;
const powerHistory = [];
const canvas = document.getElementById('sparkline');
const ctx    = canvas.getContext('2d');

function resizeCanvas(){
  canvas.width  = canvas.offsetWidth  * devicePixelRatio;
  canvas.height = canvas.offsetHeight * devicePixelRatio;
  ctx.scale(devicePixelRatio, devicePixelRatio);
}
resizeCanvas();
window.addEventListener('resize', resizeCanvas);

function drawSparkline(){
  const W = canvas.offsetWidth, H = canvas.offsetHeight;
  ctx.clearRect(0,0,W,H);
  if(powerHistory.length < 2) return;
  const maxP = Math.max(...powerHistory, 10);
  const pts  = powerHistory.map((v,i)=>({
    x:(i/(MAX_PTS-1))*W,
    y:H-(v/maxP)*(H-8)
  }));
  const grad = ctx.createLinearGradient(0,0,0,H);
  grad.addColorStop(0,'rgba(57,255,128,.4)');
  grad.addColorStop(1,'rgba(57,255,128,0)');
  ctx.beginPath();
  ctx.moveTo(pts[0].x,H);
  pts.forEach(p=>ctx.lineTo(p.x,p.y));
  ctx.lineTo(pts[pts.length-1].x,H);
  ctx.closePath();
  ctx.fillStyle=grad; ctx.fill();
  ctx.beginPath();
  pts.forEach((p,i)=>i===0?ctx.moveTo(p.x,p.y):ctx.lineTo(p.x,p.y));
  ctx.strokeStyle='#39ff80'; ctx.lineWidth=1.5; ctx.stroke();
}

function pfColor(pf){
  if(pf>=0.95) return '#39ff80';
  if(pf>=0.80) return '#f5a623';
  return '#ff3d3d';
}

async function fetchData(){
  try{
    const res  = await fetch('/data');
    const d    = await res.json();

    document.getElementById('val-v' ).textContent = d.voltage.toFixed(1);
    document.getElementById('val-i' ).textContent = d.current.toFixed(3);
    document.getElementById('val-p' ).textContent = d.power.toFixed(1);
    document.getElementById('val-va').textContent = d.va.toFixed(1);
    document.getElementById('val-e' ).textContent = d.energy.toFixed(4);

    const pf   = d.pf;
    const pfEl = document.getElementById('val-pf');
    pfEl.textContent = pf.toFixed(3);
    pfEl.style.color = pfColor(pf);

    const bar = document.getElementById('pf-bar');
    bar.style.width      = (pf * 100).toFixed(1) + '%';
    bar.style.background = pfColor(pf);

    const dot = document.getElementById('load-dot');
    const txt = document.getElementById('load-text');
    if(d.load){
      dot.className='on'; txt.className='on';
      txt.textContent='● LOAD ON — ' + d.power.toFixed(0) + ' W  |  PF ' + pf.toFixed(2);
    } else {
      dot.className='off'; txt.className='';
      txt.textContent='○ NO LOAD — Standby';
    }

    powerHistory.push(d.power);
    if(powerHistory.length > MAX_PTS) powerHistory.shift();
    drawSparkline();

    document.getElementById('status-badge').textContent='LIVE';
    document.getElementById('status-badge').className='badge ok';
    document.getElementById('last-update').textContent=new Date().toLocaleTimeString();

  } catch(e){
    document.getElementById('status-badge').textContent='OFFLINE';
    document.getElementById('status-badge').className='badge err';
  }
}

fetchData();
setInterval(fetchData, 1000);
</script>
</body>
</html>
)rawhtml";
  server.send(200, "text/html", html);
}

// ════════════════════════════════════════
//  WiFiManager AP callback
// ════════════════════════════════════════
void wifiManagerAPCallback(WiFiManager* wm) {
  Serial.println("\n╔══════════════════════════════════════╗");
  Serial.println("║   NO SAVED WIFI — SETUP MODE ACTIVE  ║");
  Serial.println("╠══════════════════════════════════════╣");
  Serial.print  ("║  AP Name  : "); Serial.println(wm->getConfigPortalSSID());
  Serial.println("║  AP Pass  : (none — open network)    ║");
  Serial.println("║  Config   : http://192.168.4.1       ║");
  Serial.println("╚══════════════════════════════════════╝\n");
}

// ════════════════════════════════════════
//  SETUP
// ════════════════════════════════════════
void setup() {
  Serial.begin(115200);
  analogReadResolution(12);
  pinMode(RESET_BTN_PIN, INPUT_PULLUP);

  // Hold BOOT button on power-up → wipe credentials & calibration
  delay(200);
  if (digitalRead(RESET_BTN_PIN) == LOW) {
    Serial.println("[RESET] Wiping WiFi credentials & Calibration...");
    WiFiManager wm;
    wm.resetSettings();
    preferences.begin("energy-meter", false);
    preferences.clear();
    preferences.end();
    Serial.println("[RESET] Done. Restarting...");
    delay(2000);
    ESP.restart();
  }

  delay(1000);
  calibrateOffsets();
  
  // Load Calibration from Flash
  preferences.begin("energy-meter", true); // true = read-only
  bool isCalibrated = preferences.getBool("calibrated", false);
  if (isCalibrated) {
    phaseShift = preferences.getInt("phaseShift", 100);
    Serial.printf("[BOOT] Loaded PHASE_SHIFT from flash: %d\n", phaseShift);
  } else {
    Serial.println("[BOOT] No calibration found. Defaulting to 100.");
    phaseShift = 100;
  }
  preferences.end();

  lastTime = millis();

  // WiFiManager — auto-connect or open portal
  WiFiManager wm;
  wm.setAPCallback(wifiManagerAPCallback);
  wm.setConfigPortalTimeout(180);

  if (!wm.autoConnect("EnergyMeter-Setup")) {
    Serial.println("[WiFi] Portal timed out — restarting...");
    delay(1000);
    ESP.restart();
  }

  Serial.println("\n[WiFi] Connected!");
  Serial.print  ("[WiFi] Dashboard → http://");
  Serial.println(WiFi.localIP());

  server.on("/",         handleRoot);
  server.on("/data",     handleData);
  server.on("/reset",    handleReset);
  server.on("/calibrate",handleCalibrate);
  server.begin();

  Serial.println("⚡ SMART ENERGY METER v6.2 — RUNNING\n");
  Serial.println("── PHASE_SHIFT tuning guide ─────────────────────");
  Serial.println("   Plug in a pure resistive load (iron/kettle).");
  Serial.println("   Click 'Auto-Calibrate Phase' on the dashboard.");
  Serial.println("   Current value: " + String(phaseShift));
  Serial.println("─────────────────────────────────────────────────\n");
}

// ════════════════════════════════════════
//  LOOP
// ════════════════════════════════════════
void loop() {
  server.handleClient();

  // Check if calibration was requested via Web UI
  if (doCalibration) {
    doCalibration = false;
    calibratePhaseShift();
  }

  // ── Take measurement ──────────────────
  Measurement m = measure();

  // ── Instant zero on no-load ───────────
  if (m.Irms == 0) {
    smoothI  = 0;
    smoothP  = 0;
    smoothVA = 0;
    smoothPF = 0;
  } else {
    smoothI  = alpha * m.Irms          + (1 - alpha) * smoothI;
    smoothP  = alpha * m.realPower     + (1 - alpha) * smoothP;
    smoothVA = alpha * m.apparentPower + (1 - alpha) * smoothVA;
    smoothPF = alpha * m.powerFactor   + (1 - alpha) * smoothPF;
  }

  smoothV = alpha * m.Vrms + (1 - alpha) * smoothV;

  // ── Energy integration ────────────────
  unsigned long now = millis();
  if (smoothI > CURRENT_NOISE_FLOOR) {
    energyWh += smoothP * ((now - lastTime) / 3600000.0f);
  }
  lastTime = now;

  // ── Serial debug ──────────────────────
  Serial.printf(
    "V: %5.1f V | I: %.3f A | P: %7.1f W | VA: %7.1f | PF: %.3f | E: %.5f kWh | %s\n",
    smoothV, smoothI, smoothP, smoothVA, smoothPF,
    energyWh / 1000.0,
    (smoothI > CURRENT_NOISE_FLOOR) ? "LOAD ON" : "NO LOAD"
  );

  delay(1000);
}