#include <Arduino.h>

constexpr uint8_t PWM_PIN = 6;
constexpr uint8_t TACH_PIN = 3; // Перенесено на протилежний бік плати

constexpr uint32_t PWM_FREQ_HZ = 25000;   // Стандарт 4-pin PWM (25 кГц)
constexpr uint8_t PWM_RES_BITS = 8;       // Діапазон 0..255
constexpr uint8_t PWM_MAX_RAW = (1U << PWM_RES_BITS) - 1;
constexpr uint8_t LEDC_CHANNEL = 0;       // Використовується лише для Arduino-ESP32 v2.x

constexpr uint8_t MAX_POWER_PERCENT = 40; // Жорсткий ліміт потужності (0..40%)
constexpr uint8_t PULSES_PER_REV = 2;     // Стандартно 2 імпульси тахометра на 1 оберт
constexpr uint32_t RPM_INTERVAL_MS = 1000;

volatile uint32_t tachPulses = 0;
uint8_t currentPercent = 0;
uint32_t lastRpmMs = 0;
String inputBuffer;

void IRAM_ATTR onTachPulse() {
    uint32_t count = tachPulses;
    tachPulses = count + 1;
}

void setupPwm() {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
    ledcAttach(PWM_PIN, PWM_FREQ_HZ, PWM_RES_BITS);
#else
    ledcSetup(LEDC_CHANNEL, PWM_FREQ_HZ, PWM_RES_BITS);
    ledcAttachPin(PWM_PIN, LEDC_CHANNEL);
#endif
}

void writePwmDuty(uint8_t duty) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
    ledcWrite(PWM_PIN, duty);
#else
    ledcWrite(LEDC_CHANNEL, duty);
#endif
}

void setFanPower(int requestedPercent) {
    int clamped = constrain(requestedPercent, 0, static_cast<int>(MAX_POWER_PERCENT));
    currentPercent = static_cast<uint8_t>(clamped);

    uint8_t duty = static_cast<uint8_t>((static_cast<uint32_t>(currentPercent) * PWM_MAX_RAW + 50) / 100);
    writePwmDuty(duty);

    if (requestedPercent > MAX_POWER_PERCENT) {
        Serial.printf("Запитано %d%% -> обмежено до %u%% (PWM %u/%u)\n",
                      requestedPercent, currentPercent, duty, PWM_MAX_RAW);
    } else if (requestedPercent < 0) {
        Serial.printf("Запитано %d%% -> обмежено до 0%% (PWM 0/%u)\n",
                      requestedPercent, PWM_MAX_RAW);
    } else {
        Serial.printf("Потужність: %u%% (PWM %u/%u)\n",
                      currentPercent, duty, PWM_MAX_RAW);
    }
}

void processCommand(String cmd) {
    cmd.trim();
    if (cmd.isEmpty()) {
        return;
    }

    if (cmd.equalsIgnoreCase("help") || cmd == "?") {
        Serial.printf("Введіть число від 0 до %u (або 'off' для 0%%, 'max' для %u%%).\n",
                      MAX_POWER_PERCENT, MAX_POWER_PERCENT);
        return;
    }

    if (cmd.equalsIgnoreCase("off") || cmd.equalsIgnoreCase("stop")) {
        setFanPower(0);
        return;
    }

    if (cmd.equalsIgnoreCase("max")) {
        setFanPower(MAX_POWER_PERCENT);
        return;
    }

    bool validNumber = true;
    for (size_t i = 0; i < cmd.length(); i++) {
        char c = cmd[i];
        if (i == 0 && (c == '-' || c == '+') && cmd.length() > 1) {
            continue;
        }
        if (!isDigit(static_cast<unsigned char>(c))) {
            validNumber = false;
            break;
        }
    }

    if (!validNumber) {
        Serial.printf("Невідома команда '%s'. Введіть 0..%u, 'off', 'max' або 'help'.\n",
                      cmd.c_str(), MAX_POWER_PERCENT);
        return;
    }

    setFanPower(cmd.toInt());
}

void setup() {
    Serial.begin(115200);
    uint32_t start = millis();
    while (!Serial && millis() - start < 3000) {
        delay(10);
    }

    setupPwm();
    setFanPower(0);

    pinMode(TACH_PIN, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(TACH_PIN), onTachPulse, FALLING);

    lastRpmMs = millis();
    Serial.println("ARCTIC S12038-8K готовий.");
    Serial.printf("PWM: GPIO %u (25 кГц) | TACH: GPIO %u | Макс: %u%%\n",
                  PWM_PIN, TACH_PIN, MAX_POWER_PERCENT);
    Serial.printf("Введіть потужність (0..%u), 'off', 'max' або 'help':\n",
                  MAX_POWER_PERCENT);
}

void loop() {
    while (Serial.available() > 0) {
        char c = static_cast<char>(Serial.read());
        if (c == '\r' || c == '\n') {
            processCommand(inputBuffer);
            inputBuffer = "";
        } else if (inputBuffer.length() < 32) {
            inputBuffer += c;
        }
    }

    uint32_t now = millis();
    if (now - lastRpmMs >= RPM_INTERVAL_MS) {
        uint32_t elapsedMs = now - lastRpmMs;
        lastRpmMs = now;

        noInterrupts();
        uint32_t pulses = tachPulses;
        tachPulses = 0;
        interrupts();

        uint32_t rpm = (pulses * 60000UL) / (PULSES_PER_REV * elapsedMs);
        Serial.printf("Стан: %u%% | %lu RPM\n",
                      currentPercent, static_cast<unsigned long>(rpm));
    }
}
