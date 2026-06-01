# Smart Energy Meter ⚡

A precision IoT energy monitoring system featuring an ESP32-based smart meter and real-time web dashboard. Measures voltage, current, power factor, reactive power, and cumulative energy consumption with calibrated accuracy.

## Features

- **Real-time Power Monitoring**: Measure voltage (RMS), current (RMS), real power, apparent power, and reactive power
- **Power Factor Tracking**: Monitor power quality and efficiency
- **Energy Accumulation**: Track total energy consumption in kWh
- **Live Dashboard**: Modern, responsive web UI with 60-second power history sparkline
- **WiFi Connectivity**: ESP32 with WiFiManager for easy network setup
- **Precision Calibration**: 3-stage calibration sweep with phase shift correction (v6.2+)
- **Flash Storage**: Persistent calibration and configuration across power cycles
- **Hardware Diagnostics**: Noise floor detection and status monitoring

## Hardware

**Sensors:**
- ZMPT101B voltage sensor (pin 35)
- SCT-013-030 current clamp (pin 34)
- BOOT button (pin 0) for device reset

**Microcontroller:** ESP32 (or compatible)

See [hardware/](hardware/) for circuit diagrams and component details.

## Repository Structure

```
smart-energy-monitoring/
├── dashboard/           Web dashboard (open embedded_webpage.html in browser)
├── firmware/            ESP32 Arduino sketch (meter.ino v6.2)
├── hardware/            Circuit diagrams and schematics
├── docs/                Technical documentation
└── images/              Reference photos and diagrams
```

## Getting Started

### 1. Upload Firmware to ESP32

1. Install [Arduino IDE](https://www.arduino.cc/en/software) and ESP32 board definitions
2. Install required libraries:
   - WiFi
   - WebServer
   - WiFiManager
   - Preferences

3. Open `firmware/meter.ino` in Arduino IDE
4. Select Tools → Board → ESP32 Dev Module (or your variant)
5. Select Tools → Port → COM port your ESP32 is on
6. Click Upload

### 2. Initial Setup

1. After upload, the ESP32 enters WiFiManager mode
2. Connect to the open WiFi network `SmartMeter-Setup`
3. A browser window should open; if not, navigate to `192.168.4.1`
4. Select your home WiFi and enter credentials
5. ESP32 connects and prints its IP address to Serial Monitor

### 3. Access the Dashboard

Open your browser to `http://<ESP32_IP>/` to view the live dashboard. The UI updates every second with current measurements.

### 4. Calibration (Optional)

The firmware includes precision calibration for:
- DC offsets (no-load calibration)
- Phase shift correction (3-stage sweep)
- Noise floor thresholds

To trigger recalibration, use the serial monitor commands or press the BOOT button to reset.

## Measurements & Calculations

| Metric | Units | Description |
|--------|-------|-------------|
| Voltage RMS | V | Line voltage magnitude |
| Current RMS | A | Load current magnitude |
| Real Power | W | Active power (P = V × I × cos φ) |
| Apparent Power | VA | Total power (S = V × I) |
| Reactive Power | VAR | Quadrature power (Q = V × I × sin φ) |
| Power Factor | — | Cosine of phase angle (0.0 – 1.0) |
| Energy Consumed | kWh | Cumulative energy integral |

## Configuration

Key calibration constants in `meter.ino`:

```cpp
float VCAL = (1180.0 * 1.385) * 0.447;  // Voltage calibration
float ICAL = 25.5;                       // Current calibration
int phaseShift = 100;                    // Phase correction offset
#define CURRENT_NOISE_FLOOR 0.50f        // Noise threshold (A)
```

Adjust these based on your sensor specifications and reference measurements.

## API Endpoints

The ESP32 web server exposes:

- `GET /` — Dashboard HTML (embedded_webpage.html)
- `GET /data` — JSON with latest measurements
- `POST /calibrate` — Trigger calibration routine
- `POST /reset` — Reset device

## Troubleshooting

| Issue | Solution |
|-------|----------|
| Cannot connect to WiFi | Hold BOOT button 5s to reset WiFiManager; reconfigure network |
| High current/voltage noise | Increase `CURRENT_NOISE_FLOOR` or check sensor wiring |
| Inaccurate readings | Run phase calibration; verify `VCAL` and `ICAL` constants |
| Dashboard shows "—" | Check ESP32 is powered and WiFi is connected; view Serial Monitor for errors |

## Contributing

Issues and pull requests welcome! Please:
1. Describe the problem or enhancement clearly
2. Include steps to reproduce for bug reports
3. Test on ESP32 hardware before submitting
4. Keep code style consistent with existing firmware

## License

No license specified. Add a `LICENSE` file if distributing (e.g., MIT, Apache 2.0).

## Resources

- [ESP32 Documentation](https://docs.espressif.com/projects/esp-idf/en/latest/)
- [Arduino IDE Setup for ESP32](https://github.com/espressif/arduino-esp32)
- [SCT-013 Current Sensor Guide](https://learn.openenergymonitor.org/electricity-monitoring/ct-sensors/introduction)
- [ZMPT101B Voltage Sensor](https://www.datasheet360.com/part/detail/zmpt101b-52c7ea0c/)

## Contact & Support

For questions or issues, open a GitHub issue in this repository.
