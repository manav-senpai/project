/*
 * ==============================================================================================
 * PROJECT: SMART VOICE-CONTROLLED WHEELCHAIR — FULL HARDWARE & CALIBRATION BENCH TEST
 * TARGET HARDWARE: ESP32 DevKit V1 (30-Pin)
 * COMPATIBILITY: ESP32 Arduino Core 2.x and 3.x+
 *
 * CONNECTED HARDWARE TESTED:
 * - TB6612FNG Dual Motor Driver + 2x 60 RPM Johnson/BO Motors (Individual PWM Calibration)
 * - PS2 Analog Joystick (VRx, VRy, SW) -> 4-Quadrant Live Visualizer
 * - HC-SR04 Ultrasonic Sensor -> Live Distance (cm)
 * - 2x IR Proximity Sensors (Left & Right) -> Surface / Edge Detection
 * - LDR Digital Module (DO) -> Light / Dark Detection
 * - Passive Buzzer -> High Beep, Low Tone, Multi-Tone Tune
 *
 * HOW TO USE:
 * 1. Flash this sketch (unplug 5V buck->VIN while USB is connected!).
 * 2. Connect phone to Wi-Fi: "Wheelchair-Test" (No password).
 * 3. Captive portal opens automatically (or browse to http://192.168.4.1).
 * ==============================================================================================
 */

#include <WiFi.h>
#include <DNSServer.h>
#include <WebServer.h>
#include <esp_arduino_version.h>

// ----------------------------------------------------------------------------------------------
// 1. PIN DEFINITIONS (30-Pin ESP32 DevKit V1 — Matches Main Firmware & README)
// ----------------------------------------------------------------------------------------------
#define LED_STATUS_PIN    2   // Onboard Blue LED

// TB6612FNG Motor Driver
#define MOTOR_PWMA_PIN    25  // Left Motor Speed (PWM)
#define MOTOR_AIN1_PIN    26  // Left Motor Dir 1
#define MOTOR_AIN2_PIN    27  // Left Motor Dir 2
#define MOTOR_STBY_PIN    14  // Standby (HIGH = Active)
#define MOTOR_BIN1_PIN    12  // Right Motor Dir 1
#define MOTOR_BIN2_PIN    13  // Right Motor Dir 2
#define MOTOR_PWMB_PIN    33  // Right Motor Speed (PWM)

// Sensors & Peripherals
#define US_TRIG_PIN       5   // HC-SR04 Trigger
#define US_ECHO_PIN       18  // HC-SR04 Echo (via 5V->3.3V divider)
#define IR_LEFT_PIN       19  // Left IR Sensor DO
#define IR_RIGHT_PIN      21  // Right IR Sensor DO
#define LDR_DIGITAL_PIN   34  // LDR Module DO (Input only)
#define BUZZER_PIN        15  // Passive Buzzer +
#define JOYSTICK_VRX_PIN  35  // PS2 Joystick X-Axis (ADC1)
#define JOYSTICK_VRY_PIN  32  // PS2 Joystick Y-Axis (ADC1)
#define ESTOP_BUTTON_PIN  23  // PS2 Joystick SW Button (Active LOW)

#define PWM_FREQ          1000
#define PWM_RESOLUTION    8   // 0 - 255
#define PWM_CHANNEL_A     0
#define PWM_CHANNEL_B     1

// ----------------------------------------------------------------------------------------------
// 2. WI-FI AP & CAPTIVE PORTAL CONFIG
// ----------------------------------------------------------------------------------------------
const char* AP_SSID = "Wheelchair-Test";
const byte DNS_PORT = 53;

DNSServer dnsServer;
WebServer server(80);

// Motor Calibration & State
int leftDir = 0;       // -1 = REV, 0 = STOP, 1 = FWD
int rightDir = 0;      // -1 = REV, 0 = STOP, 1 = FWD
int leftPwmPct = 60;   // 30% - 100%
int rightPwmPct = 60;  // 30% - 100%

// Non-blocking Multi-Tone Buzzer State
bool tunePlaying = false;
int tuneStep = 0;
unsigned long tuneTimerMs = 0;
const int tuneFreqs[] = { 900, 1400, 2100, 1400, 2600 };
const int tuneDurs[]  = { 110,  110,  130,  110,  220 };
const int tuneLen = 5;

// ----------------------------------------------------------------------------------------------
// 3. PWM CROSS-VERSION HELPERS (Core 2.x & 3.x)
// ----------------------------------------------------------------------------------------------
void writePWM_A(uint8_t duty) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
  ledcWrite(MOTOR_PWMA_PIN, duty);
#else
  ledcWrite(PWM_CHANNEL_A, duty);
#endif
}

void writePWM_B(uint8_t duty) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
  ledcWrite(MOTOR_PWMB_PIN, duty);
#else
  ledcWrite(PWM_CHANNEL_B, duty);
#endif
}

uint8_t pctToDuty(int pct) {
  pct = constrain(pct, 30, 100);
  return (uint8_t)map(pct, 0, 100, 0, 255);
}

// ----------------------------------------------------------------------------------------------
// 4. MOTOR CONTROL ENGINE
// ----------------------------------------------------------------------------------------------
void applyMotors() {
  uint8_t dutyL = pctToDuty(leftPwmPct);
  uint8_t dutyR = pctToDuty(rightPwmPct);

  digitalWrite(MOTOR_STBY_PIN, HIGH);

  // Left Motor (A)
  if (leftDir == 1) {
    digitalWrite(MOTOR_AIN1_PIN, HIGH);
    digitalWrite(MOTOR_AIN2_PIN, LOW);
    writePWM_A(dutyL);
  } else if (leftDir == -1) {
    digitalWrite(MOTOR_AIN1_PIN, LOW);
    digitalWrite(MOTOR_AIN2_PIN, HIGH);
    writePWM_A(dutyL);
  } else {
    digitalWrite(MOTOR_AIN1_PIN, LOW);
    digitalWrite(MOTOR_AIN2_PIN, LOW);
    writePWM_A(0);
  }

  // Right Motor (B)
  if (rightDir == 1) {
    digitalWrite(MOTOR_BIN1_PIN, HIGH);
    digitalWrite(MOTOR_BIN2_PIN, LOW);
    writePWM_B(dutyR);
  } else if (rightDir == -1) {
    digitalWrite(MOTOR_BIN1_PIN, LOW);
    digitalWrite(MOTOR_BIN2_PIN, HIGH);
    writePWM_B(dutyR);
  } else {
    digitalWrite(MOTOR_BIN1_PIN, LOW);
    digitalWrite(MOTOR_BIN2_PIN, LOW);
    writePWM_B(0);
  }

  digitalWrite(LED_STATUS_PIN, (leftDir != 0 || rightDir != 0) ? HIGH : LOW);

  Serial.printf("[MOTOR] L_Dir:%2d (%3d%% / %3d) | R_Dir:%2d (%3d%% / %3d)\n",
                leftDir, leftPwmPct, dutyL, rightDir, rightPwmPct, dutyR);
}

// ----------------------------------------------------------------------------------------------
// 5. SENSOR READINGS
// ----------------------------------------------------------------------------------------------
float readUltrasonicCM() {
  digitalWrite(US_TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(US_TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(US_TRIG_PIN, LOW);

  // 25ms timeout (~4.3m max range) so HTTP loop stays snappy
  unsigned long duration = pulseIn(US_ECHO_PIN, HIGH, 25000);
  if (duration == 0) return -1.0;
  return (duration * 0.0343f) / 2.0f;
}

void updateTune() {
  if (!tunePlaying) return;
  if (millis() >= tuneTimerMs) {
    if (tuneStep < tuneLen) {
      tone(BUZZER_PIN, tuneFreqs[tuneStep], tuneDurs[tuneStep]);
      tuneTimerMs = millis() + tuneDurs[tuneStep] + 25;
      tuneStep++;
    } else {
      noTone(BUZZER_PIN);
      tunePlaying = false;
    }
  }
}

// ----------------------------------------------------------------------------------------------
// 6. CAPTIVE PORTAL HTML UI (Minimalist Cream / Square Aesthetic)
// ----------------------------------------------------------------------------------------------
const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0, user-scalable=no">
  <title>Wheelchair Hardware & Calibration Test</title>
  <style>
    :root {
      --bg: #F7F5F0; --card: #FFFFFF; --sub: #EFECE6;
      --border: #DCD6CD; --dark: #1C1A18; --muted: #65605B;
      --red: #B91C1C; --red-bg: #FEF2F2; --green: #15803D; --green-bg: #F0FDF4;
      --amber: #B45309; --amber-bg: #FEF3C7;
    }
    * { box-sizing: border-box; margin: 0; padding: 0; -webkit-tap-highlight-color: transparent; }
    body {
      background: var(--bg); color: var(--dark);
      font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
      padding: 12px; max-width: 680px; margin: 0 auto;
    }
    .card {
      background: var(--card); border: 1px solid var(--border);
      padding: 14px; margin-bottom: 12px;
    }
    .hdr {
      display: flex; justify-content: space-between; align-items: center;
      border-bottom: 1px solid var(--border); padding-bottom: 8px; margin-bottom: 12px;
    }
    .hdr h2 { font-size: 12px; text-transform: uppercase; letter-spacing: 0.7px; }
    .tag {
      font-family: monospace; font-size: 11px; font-weight: 700;
      background: var(--sub); border: 1px solid var(--border); padding: 2px 6px;
    }
    .grid-2 { display: grid; grid-template-columns: 1fr 1fr; gap: 12px; }
    @media (max-width: 540px) { .grid-2 { grid-template-columns: 1fr; } }

    /* Joystick 4-Quadrant Graph */
    .joy-wrap { display: flex; flex-direction: column; align-items: center; gap: 8px; }
    canvas#joyCanvas {
      border: 1px solid var(--dark); background: #FAF8F5;
      width: 220px; height: 220px; display: block;
    }
    .joy-readout {
      font-family: monospace; font-size: 11px; width: 100%;
      display: flex; justify-content: space-between;
      background: var(--sub); border: 1px solid var(--border); padding: 6px 8px;
    }

    /* Sensor Boxes */
    .stat-box {
      background: #FAF8F5; border: 1px solid var(--border);
      padding: 10px; text-align: center;
    }
    .stat-lbl { font-family: monospace; font-size: 10px; color: var(--muted); margin-bottom: 4px; }
    .stat-val { font-family: monospace; font-size: 18px; font-weight: 800; }
    .pill-ok { background: var(--green-bg); border-color: #86EFAC; color: var(--green); }
    .pill-warn { background: var(--red-bg); border-color: #FCA5A5; color: var(--red); }
    .pill-lit { background: var(--amber-bg); border-color: #FCD34D; color: var(--amber); }

    /* Buttons & Sliders */
    .btn {
      font-family: monospace; font-size: 12px; font-weight: 700;
      padding: 12px 8px; border: 1px solid var(--border); background: var(--bg);
      color: var(--dark); cursor: pointer; border-radius: 0; width: 100%;
    }
    .btn:active { background: var(--dark); color: #FFF; }
    .btn-dark { background: var(--dark); color: #FFF; border-color: var(--dark); }
    .btn-stop { background: var(--red-bg); border-color: #F87171; color: var(--red); }
    .btn-stop:active { background: var(--red); color: #FFF; }
    .btn-row-3 { display: grid; grid-template-columns: repeat(3, 1fr); gap: 8px; }

    /* Motor Calibration */
    .cal-block {
      background: #FAF8F5; border: 1px solid var(--border);
      padding: 10px; margin-bottom: 10px;
    }
    .cal-top {
      display: flex; justify-content: space-between; align-items: center;
      font-family: monospace; font-size: 12px; font-weight: 700; margin-bottom: 6px;
    }
    .slider-row { display: flex; align-items: center; gap: 10px; }
    input[type=range] { flex: 1; height: 8px; accent-color: var(--dark); cursor: pointer; }
    .pct-val { font-family: monospace; font-size: 16px; font-weight: 800; min-width: 78px; text-align: right; }

    .summary-box {
      font-family: monospace; font-size: 12px; background: var(--dark); color: #FFF;
      padding: 10px 12px; display: flex; justify-content: space-between; flex-wrap: wrap; gap: 6px;
    }
  </style>
</head>
<body>

  <!-- Header -->
  <div class="card">
    <div style="display:flex; justify-content:space-between; align-items:center;">
      <div>
        <h1 style="font-size:17px;">Full Bench Test & PWM Calibration</h1>
        <p style="font-size:11px; color:var(--muted);">ESP32 30-Pin • TB6612FNG • Sensors</p>
      </div>
      <span class="tag" id="connTag">ONLINE</span>
    </div>
  </div>

  <!-- Row 1: Joystick 4-Quadrant Visualizer + Ultrasonic & LDR -->
  <div class="grid-2">
    <div class="card">
      <div class="hdr">
        <h2>Joystick 4-Quadrant</h2>
        <span class="tag" id="joySwTag">SW: IDLE</span>
      </div>
      <div class="joy-wrap">
        <canvas id="joyCanvas" width="220" height="220"></canvas>
        <div class="joy-readout">
          <span id="joyXY">X: 0 | Y: 0</span>
          <span id="joyQuad">CENTER</span>
        </div>
      </div>
    </div>

    <div class="card" style="display:flex; flex-direction:column; gap:10px;">
      <div class="hdr" style="margin-bottom:2px;">
        <h2>Ultrasonic & LDR</h2>
        <span class="tag">LIVE</span>
      </div>

      <div class="stat-box">
        <div class="stat-lbl">HC-SR04 ULTRASONIC DISTANCE</div>
        <div class="stat-val" id="usVal">-- cm</div>
      </div>

      <div class="stat-box" id="ldrBox">
        <div class="stat-lbl">LDR LIGHT SENSOR (DO)</div>
        <div class="stat-val" id="ldrVal">--</div>
      </div>

      <div class="hdr" style="margin:4px 0 0 0; padding-bottom:6px;">
        <h2>IR Cliff Sensors</h2>
        <span class="tag">GPIO 19 & 21</span>
      </div>
      <div class="grid-2" style="gap:8px;">
        <div class="stat-box" id="irLBox">
          <div class="stat-lbl">LEFT IR</div>
          <div class="stat-val" style="font-size:14px;" id="irLVal">--</div>
        </div>
        <div class="stat-box" id="irRBox">
          <div class="stat-lbl">RIGHT IR</div>
          <div class="stat-val" style="font-size:14px;" id="irRVal">--</div>
        </div>
      </div>
    </div>
  </div>

  <!-- Row 2: Passive Buzzer Tests -->
  <div class="card">
    <div class="hdr">
      <h2>Passive Buzzer Test</h2>
      <span class="tag">GPIO 15</span>
    </div>
    <div class="btn-row-3">
      <button class="btn" onclick="buzz('high')">🔊 HIGH BEEP<br><span style="font-size:10px;font-weight:400;">2800 Hz</span></button>
      <button class="btn" onclick="buzz('low')">🔉 LOW TONE<br><span style="font-size:10px;font-weight:400;">450 Hz</span></button>
      <button class="btn" onclick="buzz('tune')">🎵 MULTI-TONE<br><span style="font-size:10px;font-weight:400;">Siren Tune</span></button>
    </div>
  </div>

  <!-- Row 3: 60 RPM Motor PWM Calibration -->
  <div class="card">
    <div class="hdr">
      <h2>Motor PWM Speed Calibration</h2>
      <span class="tag">MIN 30% / MAX 100%</span>
    </div>

    <!-- Left Motor Slider -->
    <div class="cal-block">
      <div class="cal-top">
        <span>LEFT MOTOR (A - GPIO 25)</span>
        <span id="lDirTxt">STOP</span>
      </div>
      <div class="slider-row">
        <input type="range" id="spdL" min="30" max="100" value="60" oninput="setSpeed('L', this.value)">
        <span class="pct-val" id="pctL">60% (153)</span>
      </div>
      <div class="btn-row-3" style="margin-top:8px;">
        <button class="btn" onclick="motor('L', 1)">L FWD</button>
        <button class="btn btn-stop" onclick="motor('L', 0)">L STOP</button>
        <button class="btn" onclick="motor('L', -1)">L REV</button>
      </div>
    </div>

    <!-- Right Motor Slider -->
    <div class="cal-block">
      <div class="cal-top">
        <span>RIGHT MOTOR (B - GPIO 33)</span>
        <span id="rDirTxt">STOP</span>
      </div>
      <div class="slider-row">
        <input type="range" id="spdR" min="30" max="100" value="60" oninput="setSpeed('R', this.value)">
        <span class="pct-val" id="pctR">60% (153)</span>
      </div>
      <div class="btn-row-3" style="margin-top:8px;">
        <button class="btn" onclick="motor('R', 1)">R FWD</button>
        <button class="btn btn-stop" onclick="motor('R', 0)">R STOP</button>
        <button class="btn" onclick="motor('R', -1)">R REV</button>
      </div>
    </div>

    <!-- Synced Both-Motors Calibration Controls -->
    <div class="btn-row-3">
      <button class="btn btn-dark" onclick="both(1)">▲ BOTH FWD</button>
      <button class="btn btn-stop" onclick="both(0)">■ STOP ALL</button>
      <button class="btn btn-dark" onclick="both(-1)">▼ BOTH REV</button>
    </div>
  </div>

  <!-- Screenshot Summary Footer -->
  <div class="summary-box">
    <span id="calSummary">CAL -> LEFT: 60% (153) | RIGHT: 60% (153)</span>
    <span id="diffSummary">DIFF: 0%</span>
  </div>

  <script>
    const canvas = document.getElementById('joyCanvas');
    const ctx = canvas.getContext('2d');
    let spdTimer = null;

    function drawJoystick(nx, ny) {
      const w = canvas.width, h = canvas.height;
      const cx = w / 2, cy = h / 2;

      ctx.clearRect(0, 0, w, h);

      // Subtle quadrant shading
      ctx.fillStyle = '#FAF8F5';
      ctx.fillRect(0, 0, w, h);

      // Axes
      ctx.strokeStyle = '#8E8880';
      ctx.lineWidth = 1.5;
      ctx.beginPath();
      ctx.moveTo(cx, 0); ctx.lineTo(cx, h);
      ctx.moveTo(0, cy); ctx.lineTo(w, cy);
      ctx.stroke();

      // Center deadzone circle
      ctx.strokeStyle = '#DCD6CD';
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.arc(cx, cy, 18, 0, Math.PI * 2);
      ctx.stroke();

      // Quadrant Labels
      ctx.fillStyle = '#65605B';
      ctx.font = 'bold 10px monospace';
      ctx.fillText('(-X, +Y)', 8, 16);
      ctx.fillText('(+X, +Y)', w - 58, 16);
      ctx.fillText('(-X, -Y)', 8, h - 8);
      ctx.fillText('(+X, -Y)', w - 58, h - 8);

      // Red Dot (nx, ny in -100..100; +Y is UP on graph)
      const dx = cx + (nx / 100) * (cx - 14);
      const dy = cy - (ny / 100) * (cy - 14);

      ctx.fillStyle = '#DC2626';
      ctx.beginPath();
      ctx.arc(dx, dy, 8, 0, Math.PI * 2);
      ctx.fill();
      ctx.strokeStyle = '#7F1D1D';
      ctx.lineWidth = 1.5;
      ctx.stroke();
    }

    function pollSensors() {
      fetch('/sensors')
        .then(r => r.json())
        .then(d => {
          document.getElementById('connTag').textContent = 'ONLINE';

          // Joystick (-100..100)
          drawJoystick(d.jx, d.jy);
          document.getElementById('joyXY').textContent = `X:${d.jx} | Y:${d.jy}`;
          let q = 'CENTER';
          if (Math.abs(d.jx) > 12 || Math.abs(d.jy) > 12) {
            q = (d.jx >= 0 ? '+X' : '-X') + ', ' + (d.jy >= 0 ? '+Y' : '-Y');
          }
          document.getElementById('joyQuad').textContent = q;
          const swTag = document.getElementById('joySwTag');
          swTag.textContent = d.jsw ? 'SW: PRESSED!' : 'SW: IDLE';
          swTag.style.background = d.jsw ? '#FEF2F2' : '#EFECE6';
          swTag.style.color = d.jsw ? '#B91C1C' : '#1C1A18';

          // Ultrasonic
          document.getElementById('usVal').textContent =
            d.us < 0 ? 'OUT OF RANGE' : d.us.toFixed(1) + ' cm';

          // LDR (Standard LM393 DO: 0 = Light, 1 = Dark)
          const ldrBox = document.getElementById('ldrBox');
          const ldrVal = document.getElementById('ldrVal');
          if (d.ldr === 0) {
            ldrVal.textContent = 'LIGHT DETECTED (DO=0)';
            ldrBox.className = 'stat-box pill-lit';
          } else {
            ldrVal.textContent = 'NO LIGHT / DARK (DO=1)';
            ldrBox.className = 'stat-box';
          }

          // IR Sensors (Standard IR DO: 0 = Surface/Obstacle, 1 = Edge/Clear)
          updateIR('irLBox', 'irLVal', d.irl);
          updateIR('irRBox', 'irRVal', d.irr);
        })
        .catch(() => {
          document.getElementById('connTag').textContent = 'RETRYING...';
        });
    }

    function updateIR(boxId, valId, state) {
      const box = document.getElementById(boxId);
      const val = document.getElementById(valId);
      if (state === 0) {
        val.textContent = 'SURFACE OK (0)';
        box.className = 'stat-box pill-ok';
      } else {
        val.textContent = 'EDGE / NONE (1)';
        box.className = 'stat-box pill-warn';
      }
    }

    function buzz(mode) {
      fetch('/buzz?mode=' + mode);
    }

    function setSpeed(side, val) {
      const duty = Math.round((val / 100) * 255);
      document.getElementById('pct' + side).textContent = `${val}% (${duty})`;
      updateSummary();

      clearTimeout(spdTimer);
      spdTimer = setTimeout(() => {
        fetch(`/speed?side=${side}&val=${val}`);
      }, 35);
    }

    function motor(side, dir) {
      fetch(`/motor?side=${side}&dir=${dir}`)
        .then(r => r.text())
        .then(updateMotorLabels);
    }

    function both(dir) {
      fetch(`/both?dir=${dir}`)
        .then(r => r.text())
        .then(updateMotorLabels);
    }

    function updateMotorLabels(txt) {
      const p = txt.split('|');
      if (p.length >= 2) {
        const lbl = v => v === '1' ? 'FWD' : (v === '-1' ? 'REV' : 'STOP');
        document.getElementById('lDirTxt').textContent = lbl(p[0]);
        document.getElementById('rDirTxt').textContent = lbl(p[1]);
      }
    }

    function updateSummary() {
      const l = parseInt(document.getElementById('spdL').value, 10);
      const r = parseInt(document.getElementById('spdR').value, 10);
      const dL = Math.round((l / 100) * 255);
      const dR = Math.round((r / 100) * 255);
      document.getElementById('calSummary').textContent =
        `CAL -> LEFT: ${l}% (${dL}) | RIGHT: ${r}% (${dR})`;
      document.getElementById('diffSummary').textContent = `DIFF: ${l - r}%`;
    }

    drawJoystick(0, 0);
    setInterval(pollSensors, 130);
  </script>
</body>
</html>
)rawliteral";

// ----------------------------------------------------------------------------------------------
// 7. WEB SERVER HANDLERS
// ----------------------------------------------------------------------------------------------
void handleRoot() {
  server.send(200, "text/html", INDEX_HTML);
}

void handleCaptiveRedirect() {
  server.sendHeader("Location", "http://192.168.4.1/", true);
  server.send(302, "text/plain", "");
}

void handleSensors() {
  // Read Joystick ADC (0..4095) -> Normalize to -100..+100
  int rawX = analogRead(JOYSTICK_VRX_PIN);
  int rawY = analogRead(JOYSTICK_VRY_PIN);
  int jx = map(rawX, 0, 4095, -100, 100);
  int jy = map(rawY, 0, 4095, 100, -100); // Invert Y so pushing UP gives +Y
  if (abs(jx) < 8) jx = 0;
  if (abs(jy) < 8) jy = 0;

  int jsw = (digitalRead(ESTOP_BUTTON_PIN) == LOW) ? 1 : 0;
  float us = readUltrasonicCM();
  int ldr = digitalRead(LDR_DIGITAL_PIN);
  int irl = digitalRead(IR_LEFT_PIN);
  int irr = digitalRead(IR_RIGHT_PIN);

  String json = "{";
  json += "\"jx\":" + String(jx) + ",";
  json += "\"jy\":" + String(jy) + ",";
  json += "\"jsw\":" + String(jsw) + ",";
  json += "\"us\":" + String(us, 1) + ",";
  json += "\"ldr\":" + String(ldr) + ",";
  json += "\"irl\":" + String(irl) + ",";
  json += "\"irr\":" + String(irr);
  json += "}";

  server.send(200, "application/json", json);
}

void handleBuzz() {
  String mode = server.arg("mode");
  if (mode == "high") {
    tunePlaying = false;
    tone(BUZZER_PIN, 2800, 180);
    Serial.println("[BUZZER] High-Freq Beep (2800 Hz)");
  } else if (mode == "low") {
    tunePlaying = false;
    tone(BUZZER_PIN, 450, 350);
    Serial.println("[BUZZER] Low-Freq Tone (450 Hz)");
  } else if (mode == "tune") {
    tuneStep = 0;
    tuneTimerMs = 0;
    tunePlaying = true;
    Serial.println("[BUZZER] Multi-Tone Tune Started");
  }
  server.send(200, "text/plain", "OK");
}

void handleSpeed() {
  String side = server.arg("side");
  int val = constrain(server.arg("val").toInt(), 30, 100);
  if (side == "L") leftPwmPct = val;
  else if (side == "R") rightPwmPct = val;
  applyMotors();
  server.send(200, "text/plain", "OK");
}

void handleMotor() {
  String side = server.arg("side");
  int dir = constrain(server.arg("dir").toInt(), -1, 1);
  if (side == "L") leftDir = dir;
  else if (side == "R") rightDir = dir;
  applyMotors();
  server.send(200, "text/plain", String(leftDir) + "|" + String(rightDir));
}

void handleBoth() {
  int dir = constrain(server.arg("dir").toInt(), -1, 1);
  leftDir = dir;
  rightDir = dir;
  applyMotors();
  server.send(200, "text/plain", String(leftDir) + "|" + String(rightDir));
}

// ----------------------------------------------------------------------------------------------
// 8. SETUP & LOOP
// ----------------------------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== WHEELCHAIR FULL HARDWARE & CALIBRATION BENCH TEST ===");

  pinMode(LED_STATUS_PIN, OUTPUT);
  pinMode(MOTOR_AIN1_PIN, OUTPUT);
  pinMode(MOTOR_AIN2_PIN, OUTPUT);
  pinMode(MOTOR_BIN1_PIN, OUTPUT);
  pinMode(MOTOR_BIN2_PIN, OUTPUT);
  pinMode(MOTOR_STBY_PIN, OUTPUT);
  digitalWrite(MOTOR_STBY_PIN, HIGH);

  pinMode(US_TRIG_PIN, OUTPUT);
  pinMode(US_ECHO_PIN, INPUT);
  pinMode(IR_LEFT_PIN, INPUT);
  pinMode(IR_RIGHT_PIN, INPUT);
  pinMode(LDR_DIGITAL_PIN, INPUT);
  pinMode(ESTOP_BUTTON_PIN, INPUT_PULLUP);
  pinMode(BUZZER_PIN, OUTPUT);

#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
  ledcAttach(MOTOR_PWMA_PIN, PWM_FREQ, PWM_RESOLUTION);
  ledcAttach(MOTOR_PWMB_PIN, PWM_FREQ, PWM_RESOLUTION);
#else
  ledcSetup(PWM_CHANNEL_A, PWM_FREQ, PWM_RESOLUTION);
  ledcAttachPin(MOTOR_PWMA_PIN, PWM_CHANNEL_A);
  ledcSetup(PWM_CHANNEL_B, PWM_FREQ, PWM_RESOLUTION);
  ledcAttachPin(MOTOR_PWMB_PIN, PWM_CHANNEL_B);
#endif

  applyMotors();

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID); // Open Wi-Fi (no password)
  IPAddress apIP = WiFi.softAPIP();
  Serial.print("[WIFI] AP Started: ");
  Serial.print(AP_SSID);
  Serial.print(" | IP: ");
  Serial.println(apIP);

  dnsServer.start(DNS_PORT, "*", apIP);

  server.on("/", handleRoot);
  server.on("/sensors", handleSensors);
  server.on("/buzz", handleBuzz);
  server.on("/speed", handleSpeed);
  server.on("/motor", handleMotor);
  server.on("/both", handleBoth);

  // Captive portal triggers
  server.on("/generate_204", handleCaptiveRedirect);
  server.on("/hotspot-detect.html", handleCaptiveRedirect);
  server.on("/fwlink", handleCaptiveRedirect);
  server.on("/connecttest.txt", handleCaptiveRedirect);
  server.onNotFound(handleCaptiveRedirect);

  server.begin();
  Serial.println("[HTTP] Captive Portal running! Connect to 'Wheelchair-Test'.");
}

void loop() {
  dnsServer.processNextRequest();
  server.handleClient();
  updateTune();
}
