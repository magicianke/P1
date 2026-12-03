// Сканер пайки пульта (ESP32-S3): I2C-скан OLED и журнал изменений уровней на GPIO.
// Serial 115200 (порт «UART»). События копятся в кольцевом буфере и выдаются по команде.
// Команды: d — выдать события с прошлой выдачи, s — текущие LOW, i — повторить I2C-скан.
#include <Arduino.h>
#include <Wire.h>
#include <soc/gpio_reg.h>

namespace {

constexpr uint8_t kPins[] = {1, 2, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18,
                             21, 38, 39, 40, 41, 42, 47, 48};
constexpr int kSda = 1, kScl = 2;

constexpr uint64_t kMask = [] {
    uint64_t m = 0;
    for (uint8_t p : kPins) m |= 1ull << p;
    return m;
}();

struct Ev { uint32_t us; uint8_t pin; uint8_t level; };
constexpr size_t kBufSize = 2048;
Ev s_buf[kBufSize];
uint32_t s_head = 0;      // всего записано событий
uint32_t s_dumped = 0;    // сколько уже выдано командой d
uint64_t s_prev = 0;

inline uint64_t readAll() {
    const uint64_t lo = REG_READ(GPIO_IN_REG);
    const uint64_t hi = REG_READ(GPIO_IN1_REG);
    return (lo | (hi << 32)) & kMask;
}

void printLow(const char* title, uint64_t v) {
    Serial.printf("%s LOW:", title);
    bool any = false;
    for (int p = 0; p < 64; ++p)
        if (((kMask >> p) & 1) && !((v >> p) & 1)) { Serial.printf(" %d", p); any = true; }
    Serial.println(any ? "" : " (нет)");
}

void setupPins() {
    for (uint8_t p : kPins) pinMode(p, INPUT_PULLUP);
}

void i2cScan() {
    Wire.begin(kSda, kScl, 100000);
    Serial.print("I2C SDA=1 SCL=2, найдено:");
    int n = 0;
    for (uint8_t a = 1; a < 127; ++a) {
        Wire.beginTransmission(a);
        if (Wire.endTransmission() == 0) { Serial.printf(" 0x%02X", a); ++n; }
    }
    Serial.println(n ? "" : " ничего");
    Wire.end();
    setupPins();
}

void dump() {
    const uint32_t head = s_head;
    Serial.printf("--- DUMP uptime=%lu ms, событий %lu (всего %lu)\n", (unsigned long)millis(),
                  (unsigned long)(head - s_dumped), (unsigned long)head);
    if (head - s_dumped > kBufSize) {
        Serial.printf("потеряно %lu событий (переполнение)\n", (unsigned long)(head - s_dumped - kBufSize));
        s_dumped = head - kBufSize;
    }
    for (uint32_t i = s_dumped; i < head; ++i) {
        const Ev& e = s_buf[i % kBufSize];
        Serial.printf("%12.3f ms  GPIO%-2u %s\n", e.us / 1000.0, e.pin, e.level ? "HIGH" : "LOW");
    }
    s_dumped = head;
    printLow("Сейчас", s_prev);
    Serial.println("--- END");
}

}  // namespace

void setup() {
    Serial.begin(115200);
    delay(200);  // только в setup: дать подтяжкам и порту установиться
    Serial.println();
    Serial.println("=== S3 pin scan ===");
    i2cScan();
    delay(20);
    s_prev = readAll();
    printLow("Старт:", s_prev);
}

void loop() {
    const uint64_t cur = readAll();
    const uint64_t diff = cur ^ s_prev;
    if (diff) {
        const uint32_t t = micros();
        for (int p = 0; p < 64; ++p) {
            if (!((diff >> p) & 1)) continue;
            s_buf[s_head % kBufSize] = {t, static_cast<uint8_t>(p), static_cast<uint8_t>((cur >> p) & 1)};
            ++s_head;
        }
        s_prev = cur;
    }
    if (Serial.available()) {
        switch (Serial.read()) {
            case 'd': dump(); break;
            case 's': printLow("Сейчас", cur); break;
            case 'i': i2cScan(); s_prev = readAll(); break;
        }
    }
}
