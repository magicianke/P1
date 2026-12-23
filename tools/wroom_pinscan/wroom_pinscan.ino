// Сканер пинов для старой сборки на ESP32 WROOM: печатает каждое изменение уровня.
// Цель — выяснить, на какие GPIO припаян джойстик ALPS RKJXT1F42001.
// Serial 115200. Команда 's' — напечатать текущее состояние всех пинов.
#include <Arduino.h>
#include <soc/gpio_reg.h>

namespace {

// С подтяжкой (контакты замыкают на GND).
constexpr uint8_t kPullupPins[] = {0, 2, 4, 5, 12, 13, 14, 15, 16, 17, 18, 19, 21, 22, 23, 25, 26, 27, 32, 33};
// Только вход: у 34–39 нет внутренней подтяжки, без внешней будут «плавать».
constexpr uint8_t kInputPins[] = {34, 35, 36, 39};
// 1/3 (UART) и 6–11 (flash) не трогаем.

constexpr uint64_t kMask = [] {
    uint64_t m = 0;
    for (uint8_t p : kPullupPins) m |= 1ull << p;
    for (uint8_t p : kInputPins) m |= 1ull << p;
    return m;
}();

// Защита от «плавающих» пинов: больше kNoisyLimit переключений за секунду — пин глушится.
constexpr uint32_t kNoisyLimit = 200;
uint64_t s_muted = 0;
uint32_t s_toggles[40] = {};
uint32_t s_windowStart = 0;

uint64_t s_prev = 0;

inline uint64_t readAll() {
    const uint64_t lo = REG_READ(GPIO_IN_REG);
    const uint64_t hi = REG_READ(GPIO_IN1_REG) & 0xFF;  // GPIO32–39
    return (lo | (hi << 32)) & kMask;
}

void printState(uint64_t v, const char* title) {
    Serial.printf("%s LOW:", title);
    bool any = false;
    for (int p = 0; p < 40; ++p) {
        if (((kMask >> p) & 1) && !((v >> p) & 1)) {
            Serial.printf(" %d", p);
            any = true;
        }
    }
    Serial.println(any ? "" : " (нет)");
}

}  // namespace

void setup() {
    Serial.begin(115200);
    for (uint8_t p : kPullupPins) pinMode(p, INPUT_PULLUP);
    for (uint8_t p : kInputPins) pinMode(p, INPUT);
    delay(50);  // дать подтяжкам установиться (только в setup)
    Serial.println();
    Serial.println("=== WROOM pin scan ===");
    s_prev = readAll();
    printState(s_prev, "Старт:");
    s_windowStart = millis();
}

void loop() {
    const uint64_t cur = readAll();
    const uint64_t diff = (cur ^ s_prev) & ~s_muted;
    if (diff) {
        const uint32_t t = micros();
        for (int p = 0; p < 40; ++p) {
            if (!((diff >> p) & 1)) continue;
            Serial.printf("%10.3f ms  GPIO%-2d %s\n", t / 1000.0, p, ((cur >> p) & 1) ? "HIGH" : "LOW");
            if (++s_toggles[p] > kNoisyLimit) {
                s_muted |= 1ull << p;
                Serial.printf("GPIO%d плавает (>%lu перекл./с) — заглушен\n", p, (unsigned long)kNoisyLimit);
            }
        }
    }
    s_prev = cur;

    if (millis() - s_windowStart >= 1000) {
        s_windowStart = millis();
        memset(s_toggles, 0, sizeof s_toggles);
    }
    if (Serial.available()) {
        if (Serial.read() == 's') printState(cur, "Сейчас");
    }
}
