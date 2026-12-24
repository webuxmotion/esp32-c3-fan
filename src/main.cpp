#include <Arduino.h>

constexpr uint8_t POT_PIN = 2;             // ADC1_CH2 (вільний від PWM GPIO 6 і TACH GPIO 3)
constexpr uint8_t ADC_RES_BITS = 12;       // 0..4095
constexpr uint16_t ADC_MAX_RAW = (1U << ADC_RES_BITS) - 1;
constexpr uint8_t SAMPLES = 16;            // Усереднення проти тремтіння АЦП
constexpr uint32_t PRINT_INTERVAL_MS = 200;
constexpr uint8_t FAN_MAX_PERCENT = 40;    // Орієнтир для майбутньої прив'язки до вентилятора

float smoothedRaw = 0.0f;
uint32_t lastPrintMs = 0;

uint16_t readPotAveraged() {
    uint32_t sum = 0;
    for (uint8_t i = 0; i < SAMPLES; i++) {
        sum += analogRead(POT_PIN);
    }
    return static_cast<uint16_t>(sum / SAMPLES);
}

void setup() {
    Serial.begin(115200);
    uint32_t start = millis();
    while (!Serial && millis() - start < 3000) {
        delay(10);
    }

    analogReadResolution(ADC_RES_BITS);
    analogSetPinAttenuation(POT_PIN, ADC_11db); // Повний діапазон ~0..3.1–3.3 В

    smoothedRaw = static_cast<float>(readPotAveraged());
    lastPrintMs = millis();

    Serial.printf("Тест потенціометра B 2 кОм (WH148) на GPIO %u\n", POT_PIN);
    Serial.println("Повертайте ручку від упору до упору:");
}

void loop() {
    uint32_t now = millis();
    if (now - lastPrintMs < PRINT_INTERVAL_MS) {
        return;
    }
    lastPrintMs = now;

    uint16_t raw = readPotAveraged();
    smoothedRaw = 0.75f * smoothedRaw + 0.25f * static_cast<float>(raw);

    uint32_t mv = analogReadMilliVolts(POT_PIN);
    float potPercent = (smoothedRaw * 100.0f) / static_cast<float>(ADC_MAX_RAW);
    uint8_t fanTargetPercent = static_cast<uint8_t>((smoothedRaw * FAN_MAX_PERCENT) / ADC_MAX_RAW + 0.5f);

    Serial.printf("RAW: %4u/%u | %4lu мВ | Ручка: %5.1f%% | Для вентилятора: %2u%%\n",
                  static_cast<unsigned>(smoothedRaw + 0.5f),
                  ADC_MAX_RAW,
                  static_cast<unsigned long>(mv),
                  potPercent,
                  fanTargetPercent);
}
