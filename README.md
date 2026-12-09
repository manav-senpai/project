# Smart Voice-Controlled Wheelchair (Prototype)

**Institution:** Late G. N. Sapkal College of Engineering, Nashik  
**Department:** Electronics and Telecommunication Engineering (B.E. E&TC 2026–2027)  
**Team:** Pranjal Samadhan Sapkal (46), Purva Pradip Kothawade (30), Premal Keda Bachhav (64)  
**Guide:** Prof. S. K. Khaire  
**Target MCU:** ESP32 DevKit V1 (**30-Pin** Variant)  

---

## 📁 Repository Structure

```text
project/
├── README.md                                  # Master wiring & setup guide (this file)
├── docx/                                      # Project synopsis & BOM (₹7,600)
├── firmware/
│   └── esp32_wheelchair_firmware/
│       └── esp32_wheelchair_firmware.ino      # ESP32 BLE + Motor + Safety firmware
└── software/
    ├── index.html                             # Minimalist web controller UI
    ├── style.css                              # Cream/white square-module styling
    └── app.js                                 # Web Speech API + Web Bluetooth (BLE UART)
```

---

## ⚠️ Critical Safety Rules (Read Before Plugging Anything In!)

1. **Adjust the Buck Converter FIRST:** Before connecting the `5V` output of the buck converter to the ESP32 `VIN` pin, power the buck converter from the 12V battery and turn the onboard potentiometer until your multimeter reads **exactly `5.0V`**.
2. **Never Back-Power USB + `VIN` Together:** When flashing or monitoring the ESP32 over USB with your laptop, **disconnect the `5V` wire from the buck converter to `VIN`** (or place a Schottky diode in series) so 5V rails don't clash with your PC's USB port.
3. **Common Ground (`GND`) is Mandatory:** The `12V` battery negative, Buck Converter `OUT-`, TB6612FNG `GND`, ESP32 `GND`, and all sensor `GND` pins **must** be connected together.
4. **ESP32 GPIOs are `3.3V` Only:** Never feed a `5V` signal directly into an ESP32 GPIO pin. The HC-SR04 Ultrasonic `ECHO` pin outputs `5V` and **must** use a resistor voltage divider (detailed in Section 3).
5. **GPIO 12 Boot Strap Warning:** `GPIO 12` (`MOTOR_BIN1_PIN`) is an ESP32 boot-strapping pin. Keep TB6612FNG `BIN1` connected directly (it is high-impedance and stays low on boot), and **never** add an external pull-up resistor to `GPIO 12`.

---

## 🔋 1. Power Distribution Wiring (12V → 5V → 3.3V)

### Power Chain Diagram
```text
[12V 3S2P Li-ion Battery] <---> [12V 3S BMS Module] <---> [12.6V Charger Jack]
         │
     (+) ├────► [6A Fuse] ────► [Main Power Switch]
         │                             │
         │              ┌──────────────┴──────────────┐
         │              ▼                             ▼
         │     [5A Buck Converter]             [TB6612FNG (VM)]
         │      (Tune to 5.0V!)                (12V Motor Power)
         │              │
         │              ├────► ESP32 (VIN)
         │              ├────► HC-SR04 (VCC)
         │              └────► Headlight LEDs
         │
     (-) └────► [COMMON GROUND BUS] ──► Buck OUT-, ESP32 GND, TB6612 GND, Sensors GND
```

### Detailed Power Connections
| From | To | Wire / Note |
| :--- | :--- | :--- |
| **12V 3S2P Battery Pack** | **12V BMS Module (`B+`, `B-`, `B1`, `B2`)** | Follow BMS cell-balance wiring; BMS `P+` and `P-` become your main `12V+` and `GND`. |
| **BMS `P+` (`12V+`)** | **Fuse Holder (6A Fuse) → Main Power Switch** | Series connection on the positive rail. |
| **Main Power Switch (Out)** | **Buck Converter `IN+`** | Supplies `12V` to step-down converter. |
| **Main Power Switch (Out)** | **TB6612FNG `VM`** | `12V` motor power (digital emergency stop is handled via PS2 Joystick `SW` → ESP32 `STBY` cutoff). |
| **Buck Converter `OUT+` (`5.0V`)** | **ESP32 `VIN`** | Regulated `5V` logic supply (disconnect during USB flashing). |
| **Buck Converter `OUT+` (`5.0V`)** | **HC-SR04 `VCC`** | HC-SR04 requires `5V` for accurate ranging. |
| **ESP32 `3V3` Pin** | **TB6612FNG `VCC`**, **IR Sensors `VCC`**, **LDR `VCC`**, **PS2 Joystick `+5V/VCC`** | Clean `3.3V` logic reference so sensor outputs stay safe for ESP32 GPIOs. |
| **BMS `P-` / Battery `-`** | **All `GND` Pins** | Tie Buck `OUT-`, ESP32 `GND`, TB6612 `GND`, and all sensor `GND`s to one common terminal block. |

---

## 📌 2. Master ESP32 DevKit V1 (30-Pin) Pinout Map

All pins below match [`esp32_wheelchair_firmware.ino`](firmware/esp32_wheelchair_firmware/esp32_wheelchair_firmware.ino) exact `#define` mappings:

| ESP32 Pin | Firmware Macro | Connected Module / Pin | Signal Type / Direction |
| :--- | :--- | :--- | :--- |
| **GPIO 2** | `LED_STATUS_PIN` | Onboard Blue LED | Output (BLE Connection Status) |
| **GPIO 25** | `MOTOR_PWMA_PIN` | TB6612FNG `PWMA` | Output (Left Motor PWM) |
| **GPIO 26** | `MOTOR_AIN1_PIN` | TB6612FNG `AIN1` | Output (Left Motor Dir 1) |
| **GPIO 27** | `MOTOR_AIN2_PIN` | TB6612FNG `AIN2` | Output (Left Motor Dir 2) |
| **GPIO 14** | `MOTOR_STBY_PIN` | TB6612FNG `STBY` | Output (HIGH = Active, LOW = Cutoff) |
| **GPIO 12** | `MOTOR_BIN1_PIN` | TB6612FNG `BIN1` | Output (Right Motor Dir 1) |
| **GPIO 13** | `MOTOR_BIN2_PIN` | TB6612FNG `BIN2` | Output (Right Motor Dir 2) |
| **GPIO 33** | `MOTOR_PWMB_PIN` | TB6612FNG `PWMB` | Output (Right Motor PWM) |
| **GPIO 5** | `US_TRIG_PIN` | HC-SR04 `TRIG` | Output (10µs Trigger Pulse) |
| **GPIO 18** | `US_ECHO_PIN` | HC-SR04 `ECHO` (**via voltage divider!**) | Input (3.3V stepped-down echo) |
| **GPIO 19** | `IR_LEFT_PIN` | Left IR Sensor `OUT` / `DO` | Input (Cliff / Edge Detect) |
| **GPIO 21** | `IR_RIGHT_PIN` | Right IR Sensor `OUT` / `DO` | Input (Cliff / Edge Detect) |
| **GPIO 23** | `ESTOP_BUTTON_PIN` | PS2 Joystick `SW` (Internal Switch to `GND`) | Input (`INPUT_PULLUP`, Digital E-Stop) |
| **GPIO 4** | `HEADLIGHT_PIN` | Front LEDs (via 220Ω resistor / NPN) | Output (Headlight Control) |
| **GPIO 15** | `BUZZER_PIN` | Passive Buzzer `+` | Output (Warning Alarm) |
| **GPIO 34** | `LDR_DIGITAL_PIN` | LDR Module `DO` (Digital Out) | Input Only (Digital Dark/Light Detect) |

### Recommended Free Pins for Remaining BOM Inputs (Manual Joystick & Switches)
| ESP32 Pin | BOM Component | Pin Connection | Notes |
| :--- | :--- | :--- | :--- |
| **GPIO 35** | PS2 Joystick `VRx` | X-Axis Analog | Input only, ADC1_CH7 (safe with BLE) |
| **GPIO 32** | PS2 Joystick `VRy` | Y-Axis Analog | ADC1_CH4 (safe with BLE) |
| **GPIO 23** | PS2 Joystick `SW` | Center Press Button (to `GND`) | Already mapped to `ESTOP_BUTTON_PIN` (`INPUT_PULLUP`) |
| **GPIO 16** | Speed Switch 1 | Slow/Fast Toggle (to `GND`) | `INPUT_PULLUP` |
| **GPIO 17** | Light Control Switch | Manual Headlight Toggle (to `GND`) | `INPUT_PULLUP` |

---

## 🔌 3. Module-by-Module Wiring Details

### A. TB6612FNG Dual Motor Driver + 12V Johnson Geared Motors
The TB6612FNG separates **Logic Power (`VCC = 3.3V`)** from **Motor Power (`VM = 12V`)**.

| TB6612FNG Pin | Connect To | Purpose |
| :--- | :--- | :--- |
| `VM` | `12V` (from Main Power Switch) | High-current motor supply |
| `VCC` | ESP32 `3V3` | Logic level supply (`3.3V`) |
| `GND` (all 3 pins) | Common `GND` | Ground reference for both rails |
| `PWMA` | ESP32 `GPIO 25` | Left motor speed (PWM) |
| `AIN1` | ESP32 `GPIO 26` | Left motor direction 1 |
| `AIN2` | ESP32 `GPIO 27` | Left motor direction 2 |
| `STBY` | ESP32 `GPIO 14` | `HIGH` to enable, `LOW` to freeze |
| `BIN1` | ESP32 `GPIO 12` | Right motor direction 1 |
| `BIN2` | ESP32 `GPIO 13` | Right motor direction 2 |
| `PWMB` | ESP32 `GPIO 33` | Right motor speed (PWM) |
| `AO1` & `AO2` | **Left 12V Johnson Motor** (`+` / `-`) | Swap `AO1`/`AO2` if motor spins backward on `CMD:FWD` |
| `BO1` & `BO2` | **Right 12V Johnson Motor** (`+` / `-`) | Swap `BO1`/`BO2` if motor spins backward on `CMD:FWD` |

> **Note on Dual TB6612FNG in BOM:** Your BOM includes `2x` TB6612FNG modules. You only need **1x** TB6612FNG for two motors (`1.2A` continuous / `3.2A` peak per channel). Keep the 2nd module as a spare, OR if your Johnson motors draw >1.2A under heavy load, you can parallel channels `A+B` on one board per motor (tie `AIN1=BIN1`, `AIN2=BIN2`, `PWMA=PWMB`, `AO1=BO1`, `AO2=BO2`).

---

### B. HC-SR04 Ultrasonic Sensor (Front Obstacle Shield)
Mounted at the front center of the PVC chassis facing forward.

| HC-SR04 Pin | Connect To |
| :--- | :--- |
| `VCC` | `5V` (Buck Converter `OUT+`) |
| `GND` | Common `GND` |
| `TRIG` | ESP32 `GPIO 5` (3.3V trigger works reliably on HC-SR04) |
| `ECHO` | **Voltage Divider → ESP32 `GPIO 18`** (see below!) |

#### Required 5V → 3.3V Voltage Divider on `ECHO`
```text
HC-SR04 ECHO (5V) ──[ 1 kΩ ]──┬──► ESP32 GPIO 18 (3.3V safe!)
                              │
                           [ 2 kΩ ] (or two 1 kΩ in series)
                              │
                             GND
```

---

### C. Dual IR Proximity Sensors (Downward Cliff / Edge Protection)
Mount one on the **front-left** and one on the **front-right** underside of the chassis, angled downward (`~2–4 cm` from the floor). Adjust the onboard blue potentiometer on each IR module so the green/red indicator LED stays **ON** over the floor and turns **OFF** when lifted over a table edge or stair drop-off.

| IR Sensor | Pin | Connect To |
| :--- | :--- | :--- |
| **Left IR Module** | `VCC` | ESP32 `3V3` |
| **Left IR Module** | `GND` | Common `GND` |
| **Left IR Module** | `OUT` / `DO` | ESP32 `GPIO 19` |
| **Right IR Module** | `VCC` | ESP32 `3V3` |
| **Right IR Module** | `GND` | Common `GND` |
| **Right IR Module** | `OUT` / `DO` | ESP32 `GPIO 21` |

---

### D. Digital Emergency-Stop (PS2 Joystick Internal `SW` Button)
Instead of a separate physical killswitch, pressing the **PS2 Joystick's center push-button (`SW`)** triggers an immediate digital emergency stop:
- **PS2 Joystick `SW`** → ESP32 `GPIO 23` (`ESTOP_BUTTON_PIN`, configured with `INPUT_PULLUP`).
- Pressing the joystick straight down pulls `GPIO 23` to `GND` (Active `LOW`), immediately setting TB6612FNG `STBY` to `LOW`, braking both motors, and sounding the buzzer.

---

### E. LDR Module (`DO`) & Front Headlights
1. **3-Pin Digital LDR Module (`VCC`, `GND`, `DO`):**
   - `VCC` → ESP32 `3V3`
   - `GND` → Common `GND`
   - `DO` (Digital Out) → ESP32 `GPIO 34` *(Adjust the blue potentiometer on the LDR module to set the darkness threshold at which `DO` switches `HIGH`/`LOW`.)*
2. **Front Headlight LEDs:**
   - **Single/Low-Current LEDs:** `GPIO 4` → `220Ω` resistor → LED Anode (`+`), LED Cathode (`-`) → `GND`.
   - **High-Brightness Multi-LED Strip (Recommended):** Drive from `5V` (Buck `OUT+`) switched via an NPN transistor (e.g., `2N2222` / `BC547` with a `1kΩ` base resistor to `GPIO 4`) so the ESP32 pin isn't overloaded.

---

### F. Passive Buzzer (Siren / Alert)
- Buzzer `+` (longer leg) → ESP32 `GPIO 15` (with `100Ω` series resistor optional for pin protection)
- Buzzer `-` → Common `GND`

---

### G. PS2 Analog Joystick (Manual Backup + Digital E-Stop)
- `VCC` / `+5V` → ESP32 `3V3` *(Important: power from `3.3V` so `VRx`/`VRy` stay within `0–3.3V` ADC range!)*
- `GND` → Common `GND`
- `VRx` → ESP32 `GPIO 35`
- `VRy` → ESP32 `GPIO 32`
- `SW` → ESP32 `GPIO 23` *(Digital Emergency-Stop button!)*

---

## ✅ 4. Pre-Power-On Checklist (Before Flipping the Main Switch)

- [ ] **Continuity Check:** Use a multimeter in beep mode to verify **no short circuit** between `12V+` and `GND`, and between `5V` and `GND`.
- [ ] **Buck Converter Voltage:** Disconnect ESP32 `VIN`, power the buck converter from `12V`, and verify `OUT+` reads **`5.00V` (±0.05V)**.
- [ ] **Polarity Check:** Double-check `VM` (`12V`) vs `VCC` (`3.3V`) on the TB6612FNG—swapping `VM` and `VCC` will instantly destroy the driver IC.
- [ ] **ECHO Divider:** Confirm `HC-SR04 ECHO` goes through the `1kΩ / 2kΩ` divider before reaching `GPIO 18`.
- [ ] **Wheels Off the Ground:** Prop the PVC chassis up on blocks so the 10–12" drive wheels spin freely in the air during your first live test!
- [ ] **Pair & Test:** Open the web app in Chrome → **Connect ESP32 (BLE)** → Test `CMD:FWD`, `CMD:LFT`, `CMD:RGT`, `CMD:REV`, `CMD:STP`, and `CMD:ESTOP`. If a wheel spins backward on `Forward`, simply swap that motor's two wires (`AO1`/`AO2` or `BO1`/`BO2`).
