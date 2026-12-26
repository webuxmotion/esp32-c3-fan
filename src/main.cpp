#include <Arduino.h>

constexpr uint8_t PWM_PIN = 6;
constexpr uint8_t TACH_PIN = 3;
constexpr uint8_t POT_PIN = 2;
constexpr uint8_t FAN_PWR_PIN = 5;            // Затвор (Gate) IRLR8743PBF

constexpr uint32_t PWM_FREQ_HZ = 25000;       // Стандарт 4-pin PWM (25 кГц)
constexpr uint8_t PWM_RES_BITS = 8;           // Діапазон 0..255
constexpr uint8_t PWM_MAX_RAW = (1U << PWM_RES_BITS) - 1;
constexpr uint8_t LEDC_CHANNEL = 0;           // Лише для Arduino-ESP32 v2.x

constexpr uint8_t MAX_POWER_PERCENT = 50;     // Ліміт потужності (0..50%)
constexpr uint8_t CUTOFF_PERCENT = 3;         // При <= 3% повністю вимикаємо живлення
constexpr uint8_t PULSES_PER_REV = 2;         // 2 імпульси тахометра на 1 оберт
constexpr uint32_t MIN_TACH_PERIOD_US = 3000; // Відсікає наводки вище 10 000 RPM

constexpr uint8_t ADC_RES_BITS = 12;          // 0..4095
constexpr uint16_t ADC_MAX_RAW = (1U << ADC_RES_BITS) - 1;
constexpr uint16_t ADC_DEAD_LOW = 60;         // Мертва зона біля 0%
constexpr uint16_t ADC_DEAD_HIGH = 4035;      // Мертва зона біля максимуму (50%)
constexpr uint8_t ADC_SAMPLES = 16;

constexpr uint32_t POT_INTERVAL_MS = 20;
constexpr uint32_t RPM_INTERVAL_MS = 1000;
constexpr uint32_t POWER_OFF_DELAY_MS = 150;  // Пауза після PWM=0% перед розривом GND

volatile uint32_t tachPulses = 0;
volatile uint32_t lastTachUs = 0;
float smoothedRaw = 0.0f;
uint8_t currentPercent = 255; // Щоб гарантовано застосувати початкове положення
bool fanPowerOn = false;
bool pendingPowerOff = false;
uint32_t powerOffStartMs = 0;
uint32_t lastPotMs = 0;
uint32_t lastRpmMs = 0;

void IRAM_ATTR onTachPulse() {
    uint32_t nowUs = micros();
    if (nowUs - lastTachUs >= MIN_TACH_PERIOD_US) {
        lastTachUs = nowUs;
        uint32_t count = tachPulses;
        tachPulses = count + 1;
    }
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

void writeFanPwmPercent(uint8_t percent) {
    // Інверсія для 2N7002-7-F (відкритий стік):
    // 0% -> duty = 255 (транзистор постійно притискає PWM до GND)
    uint8_t rawDuty = static_cast<uint8_t>((static_cast<uint32_t>(percent) * PWM_MAX_RAW + 50) / 100);
    writePwmDuty(PWM_MAX_RAW - rawDuty);
}

uint16_t readPotAveraged() {
    uint32_t sum = 0;
    for (uint8_t i = 0; i < ADC_SAMPLES; i++) {
        sum += analogRead(POT_PIN);
    }
    return static_cast<uint16_t>(sum / ADC_SAMPLES);
}

void applyFanPercent(uint8_t percent, uint32_t now) {
    uint8_t clamped = constrain(percent, 0, MAX_POWER_PERCENT);
    if (clamped == currentPercent) {
        return;
    }
    currentPercent = clamped;

    if (currentPercent <= CUTOFF_PERCENT) {
        writeFanPwmPercent(0);
        if (fanPowerOn && !pendingPowerOff) {
            pendingPowerOff = true;
            powerOffStartMs = now;
        }
        return;
    }

    pendingPowerOff = false;
    if (!fanPowerOn) {
        digitalWrite(FAN_PWR_PIN, HIGH);
        fanPowerOn = true;
    }

    writeFanPwmPercent(currentPercent);
}

void setup() {
    pinMode(FAN_PWR_PIN, OUTPUT);
    digitalWrite(FAN_PWR_PIN, LOW); // Тримаємо ключ закритим із першої мілісекунди

    Serial.begin(115200);
    uint32_t start = millis();
    while (!Serial && millis() - start < 3000) {
        delay(10);
    }

    analogReadResolution(ADC_RES_BITS);
    analogSetPinAttenuation(POT_PIN, ADC_11db);

    setupPwm();
    writeFanPwmPercent(0);
    smoothedRaw = static_cast<float>(readPotAveraged());

    pinMode(TACH_PIN, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(TACH_PIN), onTachPulse, FALLING);

    uint32_t now = millis();
    lastPotMs = now;
    lastRpmMs = now;

    Serial.println("ARCTIC S12038-8K + WH148 (2 кОм) + IRLR8743PBF + 2N7002-7-F готові.");
    Serial.printf("PWM: GPIO %u (25 кГц, інверт.) | TACH: GPIO %u | POT: GPIO %u | PWR: GPIO %u | Вимкн <= %u%% | Макс: %u%%\n",
                  PWM_PIN, TACH_PIN, POT_PIN, FAN_PWR_PIN, CUTOFF_PERCENT, MAX_POWER_PERCENT);
}

void loop() {
    uint32_t now = millis();

    if (pendingPowerOff && (now - powerOffStartMs >= POWER_OFF_DELAY_MS)) {
        pendingPowerOff = false;
        fanPowerOn = false;
        digitalWrite(FAN_PWR_PIN, LOW);
    }

    if (now - lastPotMs >= POT_INTERVAL_MS) {
        lastPotMs = now;

        uint16_t raw = readPotAveraged();
        smoothedRaw = 0.80f * smoothedRaw + 0.20f * static_cast<float>(raw);

        float scaledPercent = 0.0f;
        if (smoothedRaw <= ADC_DEAD_LOW) {
            scaledPercent = 0.0f;
        } else if (smoothedRaw >= ADC_DEAD_HIGH) {
            scaledPercent = static_cast<float>(MAX_POWER_PERCENT);
        } else {
            scaledPercent = ((smoothedRaw - ADC_DEAD_LOW) * static_cast<float>(MAX_POWER_PERCENT)) /
                            static_cast<float>(ADC_DEAD_HIGH - ADC_DEAD_LOW);
        }

        // Гістерезис ±0.65% навколо поточного цілого відсотка, щоб значення не мерехтіло
        if (currentPercent == 255) {
            applyFanPercent(static_cast<uint8_t>(scaledPercent + 0.5f), now);
        } else if (scaledPercent >= static_cast<float>(currentPercent) + 0.65f ||
                   scaledPercent <= static_cast<float>(currentPercent) - 0.65f) {
            applyFanPercent(static_cast<uint8_t>(scaledPercent + 0.5f), now);
        }
    }

    if (now - lastRpmMs >= RPM_INTERVAL_MS) {
        uint32_t elapsedMs = now - lastRpmMs;
        lastRpmMs = now;

        noInterrupts();
        uint32_t pulses = tachPulses;
        tachPulses = 0;
        interrupts();

        uint32_t rpm = fanPowerOn ? (pulses * 60000UL) / (PULSES_PER_REV * elapsedMs) : 0;
        Serial.printf("RAW: %4u/%u | Потужність: %2u%% | Живлення: %s | %lu RPM\n",
                      static_cast<unsigned>(smoothedRaw + 0.5f),
                      ADC_MAX_RAW,
                      currentPercent,
                      fanPowerOn ? "ON" : "OFF",
                      static_cast<unsigned long>(rpm));
    }
}
