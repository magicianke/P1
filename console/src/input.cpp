#include "input.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <soc/gpio_reg.h>

#include "board_config.h"

namespace input {
namespace {

// Таблица пинов в порядке enum Key.
constexpr int kKeyPins[kKeyCount] = {
    cfg::kPinUp, cfg::kPinRight, cfg::kPinDown, cfg::kPinLeft,
    cfg::kPinPush, cfg::kPinBtn1, cfg::kPinBtn2,
};

static_assert(cfg::kPinEncA < 32 && cfg::kPinEncB < 32, "энкодер читается из GPIO_IN_REG (пины 0–31)");
static_assert(cfg::kEncStepsPerDetent == 4 || cfg::kEncStepsPerDetent == 2, "поддерживаются 2 или 4 шага на щелчок");

QueueHandle_t s_queue = nullptr;
volatile uint8_t s_mask = 0;

// --- Энкодер (общие с ISR данные защищены спинлоком) ---
portMUX_TYPE s_encMux = portMUX_INITIALIZER_UNLOCKED;
volatile uint8_t s_encPrev = 0;     // предыдущее состояние (A<<1)|B
volatile int8_t s_encAcc = 0;       // переходы с последнего «покоя»
volatile int32_t s_encRaw = 0;      // все переходы квадратуры
volatile int32_t s_encPending = 0;  // щелчки, ещё не отданные в очередь
volatile int32_t s_encDetents = 0;

// Переход (prev<<2)|cur → −1/0/+1. Невозможные (перескок через состояние) = 0.
constexpr int8_t kQuad[16] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};

inline uint8_t IRAM_ATTR readEnc() {
    const uint32_t in = REG_READ(GPIO_IN_REG);
    return (((in >> cfg::kPinEncA) & 1u) << 1) | ((in >> cfg::kPinEncB) & 1u);
}

void IRAM_ATTR encIsr() {
    portENTER_CRITICAL_ISR(&s_encMux);
    const uint8_t cur = readEnc();
    const int8_t d = kQuad[(s_encPrev << 2) | cur];
    s_encPrev = cur;
    if (d != 0) {
        s_encRaw += d;
        s_encAcc += d;
        // Положение покоя (фиксатор): при 4 шагах — только 11 (оба вывода отпущены, подтяжка),
        // при 2 шагах — 11 и 00. В покое решаем, был ли щелчок, и обнуляем накопитель:
        // так дребезг (+1 −1) гасится, а счёт не «уползает» относительно фиксаторов.
        const bool rest = (cur == 3) || (cfg::kEncStepsPerDetent == 2 && cur == 0);
        if (rest) {
            constexpr int8_t half = cfg::kEncStepsPerDetent / 2;
            int8_t step = 0;
            if (s_encAcc >= half) step = 1;
            else if (s_encAcc <= -half) step = -1;
            if (cfg::kEncInvert) step = -step;
            s_encDetents += step;
            s_encPending += step;
            s_encAcc = 0;
        }
    }
    portEXIT_CRITICAL_ISR(&s_encMux);
}

void push(const Event& ev) {
    xQueueSend(s_queue, &ev, 0);  // очередь полна — событие теряется, но ничего не блокируем
}

void inputTask(void*) {
    bool stable[kKeyCount] = {};
    bool lastRaw[kKeyCount] = {};
    uint32_t changedAt[kKeyCount] = {};
    bool pushTainted = false;  // за текущее замыкание GPIO15 был наклон — нажатие не засчитываем
    TickType_t wake = xTaskGetTickCount();

    for (;;) {
        const uint32_t now = millis();

        // Сырые уровни. У RKJXT при любом наклоне вместе с направлением замыкается и нажатие,
        // поэтому нажатие засчитывается, только если за всё время замыкания 15 ни одно
        // направление не было замкнуто (иначе «нажатие с лёгким наклоном» дало бы ложное нажатие,
        // когда направление отпустится раньше).
        bool rawAll[kKeyCount];
        for (int i = 0; i < kKeyCount; ++i) rawAll[i] = digitalRead(kKeyPins[i]) == LOW;
        const bool anyDir = rawAll[kUp] || rawAll[kRight] || rawAll[kDown] || rawAll[kLeft];
        if (!rawAll[kPush]) pushTainted = false;
        else if (anyDir) pushTainted = true;
        rawAll[kPush] = rawAll[kPush] && !pushTainted;

        // Кнопки: состояние принимается, если оно не менялось kDebounceMs.
        uint8_t mask = 0;
        for (int i = 0; i < kKeyCount; ++i) {
            const bool raw = rawAll[i];
            if (raw != lastRaw[i]) {
                lastRaw[i] = raw;
                changedAt[i] = now;
            } else if (raw != stable[i] && now - changedAt[i] >= cfg::kDebounceMs) {
                stable[i] = raw;
                push({raw ? EvType::Press : EvType::Release, static_cast<Key>(i), 0, now});
            }
            if (stable[i]) mask |= 1u << i;
        }
        s_mask = mask;

        // Энкодер: забираем накопленные щелчки, по событию на каждый.
        portENTER_CRITICAL(&s_encMux);
        int32_t pending = s_encPending;
        s_encPending = 0;
        portEXIT_CRITICAL(&s_encMux);
        while (pending != 0) {
            const int8_t d = pending > 0 ? 1 : -1;
            push({EvType::Encoder, kKeyCount, d, now});
            pending -= d;
        }

        vTaskDelayUntil(&wake, pdMS_TO_TICKS(cfg::kPollPeriodMs));
    }
}

}  // namespace

void begin() {
    for (int pin : kKeyPins) pinMode(pin, INPUT_PULLUP);
    pinMode(cfg::kPinEncA, INPUT_PULLUP);
    pinMode(cfg::kPinEncB, INPUT_PULLUP);
    s_encPrev = readEnc();
    attachInterrupt(cfg::kPinEncA, encIsr, CHANGE);
    attachInterrupt(cfg::kPinEncB, encIsr, CHANGE);

    s_queue = xQueueCreate(32, sizeof(Event));
    xTaskCreatePinnedToCore(inputTask, "input", 3072, nullptr, 3, nullptr, 1);
}

bool poll(Event& ev) { return xQueueReceive(s_queue, &ev, 0) == pdTRUE; }

uint8_t pressedMask() { return s_mask; }

int32_t encDetents() {
    portENTER_CRITICAL(&s_encMux);
    const int32_t v = s_encDetents;
    portEXIT_CRITICAL(&s_encMux);
    return v;
}

int32_t encRaw() {
    portENTER_CRITICAL(&s_encMux);
    const int32_t v = s_encRaw;
    portEXIT_CRITICAL(&s_encMux);
    return v;
}

const char* keyName(Key k) {
    static const char* const kNames[kKeyCount] = {"UP", "RIGHT", "DOWN", "LEFT", "PUSH", "BTN1", "BTN2"};
    return k < kKeyCount ? kNames[k] : "ENC";
}

const char* keyNameRu(Key k) {
    static const char* const kNames[kKeyCount] = {"ВВЕРХ", "ВПРАВО", "ВНИЗ", "ВЛЕВО", "НАЖАТИЕ", "КН1", "КН2"};
    return k < kKeyCount ? kNames[k] : "ЭНК";
}

}  // namespace input
