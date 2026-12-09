/*
 * ==============================================================================================
 * PROJECT: SMART VOICE-CONTROLLED WHEELCHAIR (FINAL INTEGRATED FIRMWARE)
 * INSTITUTION: Late G. N. Sapkal College of Engineering, Nashik
 * DEPARTMENT: Electronics and Telecommunication Engineering (B.E. E&TC 2026-2027)
 * STUDENTS: Pranjal Samadhan Sapkal, Purva Pradip Kothawade, Premal Bachhav
 * GUIDE: Prof. S. K. Khaire
 *
 * TARGET HARDWARE: ESP32 DevKit V1 (30-Pin Microcontroller)
 * COMPATIBILITY: ESP32 Arduino Core 2.x and 3.x+ Fully Supported!
 * COMMUNICATION: Web Bluetooth (BLE Nordic UART Service) + Local PS2 Joystick + Safety Sensors
 * BAUD RATE: 115200 bps
 * ==============================================================================================
 */

#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <esp_arduino_version.h>

// ----------------------------------------------------------------------------------------------
// 1. CALIBRATION & TUNING CONSTANTS (Adjust Here After Assembly!)
// ----------------------------------------------------------------------------------------------
#define LEFT_MOTOR_PWM      224   // Calibrated 88% (224 / 255)
#define RIGHT_MOTOR_PWM     255   // Calibrated 100% (255 / 255)

#define TIMED_TURN_ENABLED  true  // true = Voice Left/Right turns for TURN_DURATION_MS then stops
#define TURN_DURATION_MS    650   // <-- Calibrate this (ms) after wheelchair assembly!

#define JOYSTICK_THRESHOLD  50    // +/-50 on -100..+100 scale (ignores center noise)
#define OBSTACLE_STOP_CM    25.0f // Auto-brake forward motion below 25 cm

// ----------------------------------------------------------------------------------------------
// 2. PIN DEFINITIONS (30-Pin ESP32 DevKit V1)
// ----------------------------------------------------------------------------------------------
#define LED_STATUS_PIN      2   // Built-in Blue LED (BLE Connected indicator)

// TB6612FNG Dual MOSFET Motor Driver
#define MOTOR_PWMA_PIN      25  // Left Motor Speed (PWM)
#define MOTOR_AIN1_PIN      26  // Left Motor Direction 1
#define MOTOR_AIN2_PIN      27  // Left Motor Direction 2
#define MOTOR_STBY_PIN      14  // Hardware Standby (HIGH = Active, LOW = Motors Cut)
#define MOTOR_BIN1_PIN      12  // Right Motor Direction 1
#define MOTOR_BIN2_PIN      13  // Right Motor Direction 2
#define MOTOR_PWMB_PIN      33  // Right Motor Speed (PWM)

// Safety & Environment Sensors
#define US_TRIG_PIN         5   // HC-SR04 Ultrasonic Trigger
#define US_ECHO_PIN         18  // HC-SR04 Ultrasonic Echo (via 5V->3.3V divider)
#define IR_LEFT_PIN         19  // Left Ground / Cliff IR Sensor (DO)
#define IR_RIGHT_PIN        21  // Right Ground / Cliff IR Sensor (DO)
#define LDR_DIGITAL_PIN     34  // LDR Digital Out (DO - Input only)

// PS2 Joystick & Hardware Buttons (All Active LOW with INPUT_PULLUP)
#define JOYSTICK_VRX_PIN    35  // PS2 Joystick X-Axis (ADC1 CH7)
#define JOYSTICK_VRY_PIN    32  // PS2 Joystick Y-Axis (ADC1 CH4)
#define ESTOP_BUTTON_PIN    23  // PS2 Joystick Internal SW -> Digital E-Stop
#define BTN_SOS_PIN         22  // SOS Caregiver Alert Button
#define BTN_LIGHTS_PIN      17  // Manual Headlight Toggle Button
#define BTN_LOCK_PIN        16  // Park / Safety Lock Toggle Button

// Peripheral Outputs
#define HEADLIGHT_PIN       4   // Front Headlights (via resistor / transistor)
#define BUZZER_PIN          15  // Passive Buzzer

// PWM Hardware Configuration
#define PWM_FREQ            1000
#define PWM_RESOLUTION      8
#define PWM_CHANNEL_A       0
#define PWM_CHANNEL_B       1

// ----------------------------------------------------------------------------------------------
// 3. BLE NORDIC UART SERVICE UUIDS
// ----------------------------------------------------------------------------------------------
#define SERVICE_UUID           "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
#define CHARACTERISTIC_UUID_RX "6e400002-b5a3-f393-e0a9-e50e24dcca9e"
#define CHARACTERISTIC_UUID_TX "6e400003-b5a3-f393-e0a9-e50e24dcca9e"

BLEServer *pServer = NULL;
BLECharacteristic *pTxCharacteristic = NULL;
bool deviceConnected = false;
bool oldDeviceConnected = false;

// ----------------------------------------------------------------------------------------------
// 4. SYSTEM STATE VARIABLES
// ----------------------------------------------------------------------------------------------
enum WheelchairState {
  STATE_STOPPED,
  STATE_FORWARD,
  STATE_BACKWARD,
  STATE_LEFT,
  STATE_RIGHT,
  STATE_ESTOP
};

WheelchairState currentState = STATE_STOPPED;
bool systemLocked = false;
bool joystickActive = false;
bool manualLightOverride = false;
bool headlightsActive = false;

unsigned long turnStartMs = 0;
bool turnTimerActive = false;

unsigned long lastSensorPollMs = 0;
unsigned long lastHeartbeatMs = 0;
unsigned long lastBtnPollMs = 0;

// Non-blocking SOS / Buzzer state
bool sosActive = false;
int sosStep = 0;
unsigned long sosTimerMs = 0;
const int sosFreqs[] = { 2400, 0, 2400, 0, 2400, 0 };
const int sosDurs[]  = {  220, 120, 220, 120, 450, 300 };

// Button debounce memory
bool prevEstopState = HIGH;
bool prevSosState   = HIGH;
bool prevLightState = HIGH;
bool prevLockState  = HIGH;

// ----------------------------------------------------------------------------------------------
// 5. FUNCTION DECLARATIONS & PWM WRAPPERS
// ----------------------------------------------------------------------------------------------
void initHardwarePins();
void applyMotorOutputs(WheelchairState state);
void processIncomingCommand(String cmd);
void sendTelemetry(String msg);
void printBanner();
void printStatusBox(const char* action, const char* source);
float readUltrasonicCM();
void updateSensorsAndSafety();
void updateJoystick();
void updateButtons();
void updateSOS();
void triggerShortBeep(int freq, int durMs);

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

// ----------------------------------------------------------------------------------------------
// 6. BLE CALLBACKS
// ----------------------------------------------------------------------------------------------
class MyServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer* pServer) {
    deviceConnected = true;
    digitalWrite(LED_STATUS_PIN, HIGH);
    Serial.println("\n[BLE] Smartphone Connected! Voice & App Pipeline ONLINE.");
  }

  void onDisconnect(BLEServer* pServer) {
    deviceConnected = false;
    digitalWrite(LED_STATUS_PIN, LOW);
    if (!joystickActive) {
      currentState = STATE_STOPPED;
      turnTimerActive = false;
      applyMotorOutputs(STATE_STOPPED);
    }
    Serial.println("\n[BLE] Smartphone Disconnected. Motors safely stopped.");
  }
};

class MyCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *pCharacteristic) {
    String rxValue = pCharacteristic->getValue().c_str();
    rxValue.trim();
    if (rxValue.length() > 0) {
      processIncomingCommand(rxValue);
    }
  }
};

// ----------------------------------------------------------------------------------------------
// 7. SETUP
// ----------------------------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(800);

  printBanner();
  initHardwarePins();

  BLEDevice::init("Wheelchair-ESP32");
  pServer = BLEDevice::createServer();
  pServer->setCallbacks(new MyServerCallbacks());

  BLEService *pService = pServer->createService(SERVICE_UUID);
  pTxCharacteristic = pService->createCharacteristic(
                        CHARACTERISTIC_UUID_TX,
                        BLECharacteristic::PROPERTY_NOTIFY
                      );
  pTxCharacteristic->addDescriptor(new BLE2902());

  BLECharacteristic *pRxCharacteristic = pService->createCharacteristic(
                                           CHARACTERISTIC_UUID_RX,
                                           BLECharacteristic::PROPERTY_WRITE
                                         );
  pRxCharacteristic->setCallbacks(new MyCallbacks());

  pService->start();

  BLEAdvertising *pAdvertising = BLEDevice::getAdvertising();
  pAdvertising->addServiceUUID(SERVICE_UUID);
  pAdvertising->setScanResponse(true);
  pAdvertising->setMinPreferred(0x06);
  pAdvertising->setMinPreferred(0x12);
  BLEDevice::startAdvertising();

  Serial.println("[INIT] BLE Advertising as 'Wheelchair-ESP32'. Ready!");
}

// ----------------------------------------------------------------------------------------------
// 8. MAIN LOOP
// ----------------------------------------------------------------------------------------------
void loop() {
  // Handle BLE Re-advertising
  if (!deviceConnected && oldDeviceConnected) {
    delay(300);
    pServer->startAdvertising();
    Serial.println("[BLE] Re-advertising...");
    oldDeviceConnected = deviceConnected;
  }
  if (deviceConnected && !oldDeviceConnected) {
    oldDeviceConnected = deviceConnected;
  }

  // 1. Check Physical Buttons (Joystick SW E-Stop, SOS, Lights, Park Lock)
  updateButtons();

  // 2. Check Timed Voice Turn Completion
  if (turnTimerActive && (millis() - turnStartMs >= TURN_DURATION_MS)) {
    turnTimerActive = false;
    currentState = STATE_STOPPED;
    applyMotorOutputs(STATE_STOPPED);
    printStatusBox("TIMED TURN COMPLETE -> STOP", "TIMER");
    sendTelemetry("ACK:TURN_DONE");
  }

  // 3. Read Local PS2 Joystick (Threshold +/-50, overrides voice when pushed)
  updateJoystick();

  // 4. Poll Safety Sensors (Ultrasonic <25cm, IR Cliff, LDR Auto-Lights) every 80ms
  if (millis() - lastSensorPollMs >= 80) {
    lastSensorPollMs = millis();
    updateSensorsAndSafety();
  }

  // 5. Non-blocking SOS Siren Handler
  updateSOS();

  // 6. Idle Serial Heartbeat
  if (millis() - lastHeartbeatMs > 8000) {
    lastHeartbeatMs = millis();
    if (!deviceConnected) {
      Serial.println("[IDLE] Waiting for BLE Web App (Joystick & Safety active locally)");
    }
  }

  delay(10);
}

// ----------------------------------------------------------------------------------------------
// 9. VOICE / APP COMMAND PROCESSOR
// ----------------------------------------------------------------------------------------------
void processIncomingCommand(String cmd) {
  cmd.toUpperCase();
  Serial.printf("\n[BLE RX] %s\n", cmd.c_str());

  // Always allow ESTOP, STOP, and SOS even if locked
  if (cmd == "CMD:ESTOP") {
    sosActive = false;
    turnTimerActive = false;
    currentState = STATE_ESTOP;
    applyMotorOutputs(STATE_ESTOP);
    triggerShortBeep(2200, 250);
    printStatusBox("EMERGENCY STOP", "APP / VOICE");
    sendTelemetry("ACK:ESTOP_TRIGGERED");
    return;
  }
  if (cmd == "CMD:STP") {
    sosActive = false;
    turnTimerActive = false;
    currentState = STATE_STOPPED;
    applyMotorOutputs(STATE_STOPPED);
    printStatusBox("STOP", "APP / VOICE");
    sendTelemetry("ACK:STOP_OK");
    return;
  }
  if (cmd == "CMD:SOS") {
    sosActive = !sosActive;
    sosStep = 0;
    sosTimerMs = 0;
    if (!sosActive) noTone(BUZZER_PIN);
    Serial.printf("[SOS] %s\n", sosActive ? "ACTIVATED!" : "CANCELLED");
    sendTelemetry(sosActive ? "ALERT:SOS_ON" : "ACK:SOS_OFF");
    return;
  }

  // Check Park Lock or active Joystick override
  if (systemLocked) {
    Serial.println("[LOCKED] System is in PARK LOCK mode. Command ignored.");
    sendTelemetry("WARN:SYSTEM_LOCKED");
    return;
  }
  if (joystickActive) {
    Serial.println("[OVERRIDE] Manual joystick active. Voice command ignored.");
    return;
  }

  if (cmd == "CMD:FWD") {
    turnTimerActive = false;
    currentState = STATE_FORWARD;
    applyMotorOutputs(STATE_FORWARD);
    printStatusBox("FORWARD (L:88% R:100%)", "APP / VOICE");
    sendTelemetry("ACK:FORWARD_OK");
  }
  else if (cmd == "CMD:REV") {
    turnTimerActive = false;
    currentState = STATE_BACKWARD;
    applyMotorOutputs(STATE_BACKWARD);
    printStatusBox("BACKWARD (L:88% R:100%)", "APP / VOICE");
    sendTelemetry("ACK:BACKWARD_OK");
  }
  else if (cmd == "CMD:LFT") {
    currentState = STATE_LEFT;
    applyMotorOutputs(STATE_LEFT);
    if (TIMED_TURN_ENABLED) {
      turnStartMs = millis();
      turnTimerActive = true;
    }
    printStatusBox("PIVOT LEFT", "APP / VOICE");
    sendTelemetry("ACK:LEFT_OK");
  }
  else if (cmd == "CMD:RGT") {
    currentState = STATE_RIGHT;
    applyMotorOutputs(STATE_RIGHT);
    if (TIMED_TURN_ENABLED) {
      turnStartMs = millis();
      turnTimerActive = true;
    }
    printStatusBox("PIVOT RIGHT", "APP / VOICE");
    sendTelemetry("ACK:RIGHT_OK");
  }
  else if (cmd == "CMD:LGT_ON") {
    manualLightOverride = true;
    headlightsActive = true;
    digitalWrite(HEADLIGHT_PIN, HIGH);
    sendTelemetry("ACK:LIGHTS_ON");
  }
  else if (cmd == "CMD:LGT_OFF") {
    manualLightOverride = false;
    headlightsActive = false;
    digitalWrite(HEADLIGHT_PIN, LOW);
    sendTelemetry("ACK:LIGHTS_OFF");
  }
}

// ----------------------------------------------------------------------------------------------
// 10. PS2 JOYSTICK CONTROLLER (4-Sample Smoothed, Threshold +/-50)
// ----------------------------------------------------------------------------------------------
void updateJoystick() {
  if (systemLocked) return;

  long sumX = 0, sumY = 0;
  for (int i = 0; i < 4; i++) {
    sumX += analogRead(JOYSTICK_VRX_PIN);
    sumY += analogRead(JOYSTICK_VRY_PIN);
  }
  int jx = map(sumX / 4, 0, 4095, -100, 100);
  int jy = map(sumY / 4, 0, 4095, 100, -100); // Pushing UP = +Y

  bool pushed = (abs(jx) > JOYSTICK_THRESHOLD) || (abs(jy) > JOYSTICK_THRESHOLD);

  if (pushed) {
    joystickActive = true;
    turnTimerActive = false; // Cancel any timed voice turn

    WheelchairState target = STATE_STOPPED;
    if (abs(jy) >= abs(jx)) {
      target = (jy > 0) ? STATE_FORWARD : STATE_BACKWARD;
    } else {
      target = (jx > 0) ? STATE_RIGHT : STATE_LEFT;
    }

    if (target != currentState) {
      currentState = target;
      applyMotorOutputs(currentState);
      printStatusBox(
        target == STATE_FORWARD ? "FORWARD" :
        target == STATE_BACKWARD ? "BACKWARD" :
        target == STATE_LEFT ? "LEFT" : "RIGHT",
        "JOYSTICK"
      );
    }
  } else if (joystickActive) {
    // Joystick returned inside +/-50 deadzone -> stop cleanly
    joystickActive = false;
    currentState = STATE_STOPPED;
    applyMotorOutputs(STATE_STOPPED);
    printStatusBox("CENTERED -> STOP", "JOYSTICK");
  }
}

// ----------------------------------------------------------------------------------------------
// 11. SAFETY SENSORS (ULTRASONIC + DUAL IR + LDR)
// ----------------------------------------------------------------------------------------------
float readUltrasonicCM() {
  digitalWrite(US_TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(US_TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(US_TRIG_PIN, LOW);

  unsigned long duration = pulseIn(US_ECHO_PIN, HIGH, 20000); // 20ms max (~3.4m)
  if (duration == 0) return -1.0f;
  return (duration * 0.0343f) / 2.0f;
}

void updateSensorsAndSafety() {
  // 1. Auto Headlights from LDR DO (unless manual override is ON)
  if (!manualLightOverride) {
    bool isDark = (digitalRead(LDR_DIGITAL_PIN) == HIGH); // Standard LM393 DO: HIGH = Dark
    if (isDark != headlightsActive) {
      headlightsActive = isDark;
      digitalWrite(HEADLIGHT_PIN, headlightsActive ? HIGH : LOW);
    }
  }

  // 2. Forward Collision & Cliff Protection (Active only when driving FORWARD)
  if (currentState == STATE_FORWARD) {
    float dist = readUltrasonicCM();
    bool obstacle = (dist > 0.5f && dist < OBSTACLE_STOP_CM);
    bool cliffL = (digitalRead(IR_LEFT_PIN) == HIGH);
    bool cliffR = (digitalRead(IR_RIGHT_PIN) == HIGH);

    if (obstacle || cliffL || cliffR) {
      turnTimerActive = false;
      currentState = STATE_STOPPED;
      applyMotorOutputs(STATE_STOPPED);
      triggerShortBeep(2600, 200);

      if (obstacle) {
        Serial.printf("[SAFETY] OBSTACLE DETECTED (%.1f cm)! Forward motion halted.\n", dist);
        sendTelemetry("ALERT:OBSTACLE");
      } else {
        Serial.printf("[SAFETY] CLIFF / EDGE DETECTED (L:%d R:%d)! Forward motion halted.\n", cliffL, cliffR);
        sendTelemetry("ALERT:CLIFF");
      }
    }
  }
}

// ----------------------------------------------------------------------------------------------
// 12. HARDWARE BUTTONS (Joystick SW E-Stop, SOS, Lights, Park Lock)
// ----------------------------------------------------------------------------------------------
void updateButtons() {
  if (millis() - lastBtnPollMs < 40) return;
  lastBtnPollMs = millis();

  bool estopNow = digitalRead(ESTOP_BUTTON_PIN);
  bool sosNow   = digitalRead(BTN_SOS_PIN);
  bool lightNow = digitalRead(BTN_LIGHTS_PIN);
  bool lockNow  = digitalRead(BTN_LOCK_PIN);

  // Joystick SW -> Digital E-Stop (Falling Edge)
  if (prevEstopState == HIGH && estopNow == LOW) {
    sosActive = false;
    turnTimerActive = false;
    currentState = STATE_ESTOP;
    applyMotorOutputs(STATE_ESTOP);
    triggerShortBeep(2200, 250);
    printStatusBox("DIGITAL E-STOP", "JOYSTICK SW");
    sendTelemetry("ACK:ESTOP_TRIGGERED");
  }

  // SOS Caregiver Button (GPIO 22)
  if (prevSosState == HIGH && sosNow == LOW) {
    sosActive = !sosActive;
    sosStep = 0;
    sosTimerMs = 0;
    if (!sosActive) noTone(BUZZER_PIN);
    Serial.printf("[BTN] SOS %s\n", sosActive ? "TRIGGERED!" : "CLEARED");
    sendTelemetry(sosActive ? "ALERT:SOS_ON" : "ACK:SOS_OFF");
  }

  // Manual Headlight Toggle (GPIO 17)
  if (prevLightState == HIGH && lightNow == LOW) {
    manualLightOverride = !manualLightOverride;
    headlightsActive = manualLightOverride;
    digitalWrite(HEADLIGHT_PIN, headlightsActive ? HIGH : LOW);
    Serial.printf("[BTN] Headlights Manual: %s\n", headlightsActive ? "ON" : "AUTO");
  }

  // Park / Safety Lock Toggle (GPIO 16)
  if (prevLockState == HIGH && lockNow == LOW) {
    systemLocked = !systemLocked;
    if (systemLocked) {
      turnTimerActive = false;
      currentState = STATE_STOPPED;
      applyMotorOutputs(STATE_STOPPED);
      triggerShortBeep(1200, 150);
    } else {
      triggerShortBeep(2000, 100);
    }
    Serial.printf("[BTN] Park Lock: %s\n", systemLocked ? "LOCKED" : "UNLOCKED");
    sendTelemetry(systemLocked ? "ACK:LOCKED" : "ACK:UNLOCKED");
  }

  prevEstopState = estopNow;
  prevSosState   = sosNow;
  prevLightState = lightNow;
  prevLockState  = lockNow;
}

void updateSOS() {
  if (!sosActive) return;
  if (millis() >= sosTimerMs) {
    if (sosFreqs[sosStep] > 0) {
      tone(BUZZER_PIN, sosFreqs[sosStep], sosDurs[sosStep]);
      digitalWrite(HEADLIGHT_PIN, HIGH);
    } else {
      noTone(BUZZER_PIN);
      digitalWrite(HEADLIGHT_PIN, LOW);
    }
    sosTimerMs = millis() + sosDurs[sosStep];
    sosStep = (sosStep + 1) % 6;
  }
}

void triggerShortBeep(int freq, int durMs) {
  if (!sosActive) {
    tone(BUZZER_PIN, freq, durMs);
  }
}

// ----------------------------------------------------------------------------------------------
// 13. CALIBRATED MOTOR OUTPUTS (LEFT = 224 [88%], RIGHT = 255 [100%])
// ----------------------------------------------------------------------------------------------
void applyMotorOutputs(WheelchairState state) {
  if (state != STATE_ESTOP) {
    digitalWrite(MOTOR_STBY_PIN, HIGH);
  }

  switch (state) {
    case STATE_FORWARD:
      digitalWrite(MOTOR_AIN1_PIN, HIGH); digitalWrite(MOTOR_AIN2_PIN, LOW);
      writePWM_A(LEFT_MOTOR_PWM);
      digitalWrite(MOTOR_BIN1_PIN, HIGH); digitalWrite(MOTOR_BIN2_PIN, LOW);
      writePWM_B(RIGHT_MOTOR_PWM);
      break;

    case STATE_BACKWARD:
      digitalWrite(MOTOR_AIN1_PIN, LOW); digitalWrite(MOTOR_AIN2_PIN, HIGH);
      writePWM_A(LEFT_MOTOR_PWM);
      digitalWrite(MOTOR_BIN1_PIN, LOW); digitalWrite(MOTOR_BIN2_PIN, HIGH);
      writePWM_B(RIGHT_MOTOR_PWM);
      break;

    case STATE_LEFT:
      digitalWrite(MOTOR_AIN1_PIN, LOW); digitalWrite(MOTOR_AIN2_PIN, HIGH);
      writePWM_A(LEFT_MOTOR_PWM);
      digitalWrite(MOTOR_BIN1_PIN, HIGH); digitalWrite(MOTOR_BIN2_PIN, LOW);
      writePWM_B(RIGHT_MOTOR_PWM);
      break;

    case STATE_RIGHT:
      digitalWrite(MOTOR_AIN1_PIN, HIGH); digitalWrite(MOTOR_AIN2_PIN, LOW);
      writePWM_A(LEFT_MOTOR_PWM);
      digitalWrite(MOTOR_BIN1_PIN, LOW); digitalWrite(MOTOR_BIN2_PIN, HIGH);
      writePWM_B(RIGHT_MOTOR_PWM);
      break;

    case STATE_STOPPED:
    case STATE_ESTOP:
    default:
      digitalWrite(MOTOR_AIN1_PIN, LOW); digitalWrite(MOTOR_AIN2_PIN, LOW);
      writePWM_A(0);
      digitalWrite(MOTOR_BIN1_PIN, LOW); digitalWrite(MOTOR_BIN2_PIN, LOW);
      writePWM_B(0);
      if (state == STATE_ESTOP) {
        digitalWrite(MOTOR_STBY_PIN, LOW);
      }
      break;
  }
}

// ----------------------------------------------------------------------------------------------
// 14. PIN INITIALIZATION & SERIAL LOGGING
// ----------------------------------------------------------------------------------------------
void initHardwarePins() {
  pinMode(LED_STATUS_PIN, OUTPUT);
  digitalWrite(LED_STATUS_PIN, LOW);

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
  pinMode(BTN_SOS_PIN, INPUT_PULLUP);
  pinMode(BTN_LIGHTS_PIN, INPUT_PULLUP);
  pinMode(BTN_LOCK_PIN, INPUT_PULLUP);

  pinMode(HEADLIGHT_PIN, OUTPUT);
  digitalWrite(HEADLIGHT_PIN, LOW);
  pinMode(BUZZER_PIN, OUTPUT);

#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
  ledcAttach(MOTOR_PWMA_PIN, PWM_FREQ, PWM_RESOLUTION);
  ledcAttach(MOTOR_PWMB_PIN, PWM_FREQ, PWM_RESOLUTION);
  ledcWrite(MOTOR_PWMA_PIN, 0);
  ledcWrite(MOTOR_PWMB_PIN, 0);
#else
  ledcSetup(PWM_CHANNEL_A, PWM_FREQ, PWM_RESOLUTION);
  ledcAttachPin(MOTOR_PWMA_PIN, PWM_CHANNEL_A);
  ledcWrite(PWM_CHANNEL_A, 0);
  ledcSetup(PWM_CHANNEL_B, PWM_FREQ, PWM_RESOLUTION);
  ledcAttachPin(MOTOR_PWMB_PIN, PWM_CHANNEL_B);
  ledcWrite(PWM_CHANNEL_B, 0);
#endif
}

void sendTelemetry(String msg) {
  if (deviceConnected && pTxCharacteristic) {
    pTxCharacteristic->setValue(msg.c_str());
    pTxCharacteristic->notify();
  }
}

void printBanner() {
  Serial.println();
  Serial.println("+------------------------------------------------------------------+");
  Serial.println("|          SMART VOICE-CONTROLLED WHEELCHAIR (INTEGRATED)          |");
  Serial.println("|  Calibrated Constant PWM -> LEFT: 88% (224) | RIGHT: 100% (255)  |");
  Serial.println("+------------------------------------------------------------------+");
}

void printStatusBox(const char* action, const char* source) {
  Serial.println("  ┌────────────────────────────────────────────────────────────┐");
  Serial.printf ("  │ ACTION : %-50s│\n", action);
  Serial.printf ("  │ SOURCE : %-50s│\n", source);
  Serial.println("  └────────────────────────────────────────────────────────────┘");
}
