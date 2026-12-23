// Этап 1: тест адресной ленты подсветки на плате P1 rev 1.0.
// Отдельный скетч, основную прошивку не трогает.
//
// Подключение (временное, через гребёнку H3, без преобразователя уровня):
//   красный (+)   → H3 pin 2 (+5 В от USB через перемычку IN-OUT)
//   зелёный (DIN) → 239 Ом → H3 pin 3 (LED_DATA_3.3V = GPIO45)
//   чёрный (GND)  → H3 pin 20
// Питание ТОЛЬКО от USB, 12 В не подключать (IN-OUT замкнута, см. docs/hardware.md).
//
// Команды в Serial (одна буква, Enter не обязателен):
//   c       — режим «счётчик» вкл/выкл
//   o       — следующий порядок цветов (GRB → RGB → BRG)
//   1/2/3   — порядок GRB / RGB / BRG
//   + / -   — яркость
//   n       — следующий эффект
//   h, ?    — справка и текущие настройки
#include <FastLED.h>

// Пин берётся из docs/hardware.md (LED_DATA_3.3V). В src/board_config.h он
// не продублирован: скетч из tests/ не видит src/ основной прошивки.
constexpr uint8_t kLedPin = 45;
constexpr uint16_t kNumLeds = 120;         // с запасом, реальное число узнаём счётчиком
constexpr uint8_t kStartBrightness = 20;   // из 255
constexpr uint8_t kBrightnessStep = 5;
constexpr uint32_t kPowerVolts = 5;
constexpr uint32_t kPowerMilliamps = 400;  // лимит тока от USB
constexpr uint32_t kEffectMs = 3000;
constexpr uint32_t kCounterStepMs = 300;
constexpr uint32_t kFrameMs = 20;          // ~50 кадров/с

// Логический буфер (в нём рисуют эффекты) и выходной, который уходит в ленту.
// FastLED сконфигурирован как RGB, а перестановку каналов делаем сами,
// чтобы порядок цветов можно было менять без перепрошивки.
CRGB leds[kNumLeds];
CRGB out[kNumLeds];

enum class Order : uint8_t { GRB, RGB, BRG };
const char *const kOrderNames[] = {"GRB", "RGB", "BRG"};

enum class Effect : uint8_t { Red, Green, Blue, Dot, Rainbow, Count };
const char *const kEffectNames[] = {"все красные", "все зелёные", "все синие",
                                    "бегущая белая точка", "радуга"};

Order order = Order::GRB;
uint8_t brightness = kStartBrightness;
Effect effect = Effect::Red;
uint32_t effectStart = 0;
uint32_t lastFrame = 0;

bool counterMode = false;
uint16_t counterLit = 0;  // сколько светодиодов уже зажжено
uint32_t counterLast = 0;

void printSettings() {
  Serial.printf("[настройки] порядок=%s яркость=%u/255 лимит=%luВ/%luмА светодиодов=%u пин=GPIO%u режим=%s\n",
                kOrderNames[static_cast<uint8_t>(order)], brightness,
                (unsigned long)kPowerVolts, (unsigned long)kPowerMilliamps, kNumLeds, kLedPin,
                counterMode ? "счётчик" : "эффекты");
}

void printHelp() {
  Serial.println("Команды: c — счётчик, o — сменить порядок, 1/2/3 — GRB/RGB/BRG, +/- — яркость, n — след. эффект, h — справка");
  printSettings();
}

void startEffect(Effect e) {
  effect = e;
  effectStart = millis();
  Serial.printf("[эффект] %s\n", kEffectNames[static_cast<uint8_t>(e)]);
}

void startCounter() {
  counterMode = true;
  counterLit = 0;
  counterLast = millis() - kCounterStepMs;  // первый светодиод — сразу
  fill_solid(leds, kNumLeds, CRGB::Black);
  Serial.println("[счётчик] старт: светодиоды зажигаются по одному, раз в 300 мс. Повторно c — выход");
}

// Копирует логический буфер в выходной с перестановкой каналов под порядок ленты.
void remapAndShow() {
  for (uint16_t i = 0; i < kNumLeds; ++i) {
    const CRGB &c = leds[i];
    switch (order) {
      case Order::GRB: out[i] = CRGB(c.g, c.r, c.b); break;
      case Order::RGB: out[i] = c; break;
      case Order::BRG: out[i] = CRGB(c.b, c.r, c.g); break;
    }
  }
  FastLED.show();
}

void handleSerial() {
  while (Serial.available() > 0) {
    const char ch = static_cast<char>(Serial.read());
    switch (ch) {
      case 'c':
      case 'C':
        if (counterMode) {
          counterMode = false;
          Serial.println("[счётчик] выход в цикл эффектов");
          startEffect(Effect::Red);
        } else {
          startCounter();
        }
        printSettings();
        break;
      case 'o':
      case 'O':
        order = static_cast<Order>((static_cast<uint8_t>(order) + 1) % 3);
        printSettings();
        break;
      case '1': order = Order::GRB; printSettings(); break;
      case '2': order = Order::RGB; printSettings(); break;
      case '3': order = Order::BRG; printSettings(); break;
      case '+':
      case '=':
        brightness = brightness > 255 - kBrightnessStep ? 255 : brightness + kBrightnessStep;
        FastLED.setBrightness(brightness);
        printSettings();
        break;
      case '-':
      case '_':
        brightness = brightness < kBrightnessStep ? 0 : brightness - kBrightnessStep;
        FastLED.setBrightness(brightness);
        printSettings();
        break;
      case 'n':
      case 'N':
        if (!counterMode) {
          startEffect(static_cast<Effect>((static_cast<uint8_t>(effect) + 1) % static_cast<uint8_t>(Effect::Count)));
        }
        break;
      case 'h':
      case 'H':
      case '?':
        printHelp();
        break;
      default:
        break;  // \r, \n и прочее игнорируем
    }
  }
}

void renderEffect(uint32_t now) {
  if (now - effectStart >= kEffectMs) {
    startEffect(static_cast<Effect>((static_cast<uint8_t>(effect) + 1) % static_cast<uint8_t>(Effect::Count)));
  }
  const uint32_t t = now - effectStart;
  switch (effect) {
    case Effect::Red: fill_solid(leds, kNumLeds, CRGB(255, 0, 0)); break;
    case Effect::Green: fill_solid(leds, kNumLeds, CRGB(0, 255, 0)); break;
    case Effect::Blue: fill_solid(leds, kNumLeds, CRGB(0, 0, 255)); break;
    case Effect::Dot: {
      // Точка проходит все 120 позиций за время эффекта.
      fill_solid(leds, kNumLeds, CRGB::Black);
      leds[(t * kNumLeds / kEffectMs) % kNumLeds] = CRGB::White;
      break;
    }
    case Effect::Rainbow:
      fill_rainbow(leds, kNumLeds, static_cast<uint8_t>(t / 10), 255 / 30);
      break;
    default: break;
  }
}

void renderCounter(uint32_t now) {
  if (now - counterLast < kCounterStepMs) return;
  counterLast = now;
  if (counterLit >= kNumLeds) {
    // Дошли до конца буфера — начинаем заново.
    fill_solid(leds, kNumLeds, CRGB::Black);
    counterLit = 0;
    Serial.println("[счётчик] конец буфера, начинаю заново");
  }
  leds[counterLit++] = CRGB::White;
  Serial.printf("[счётчик] светодиод %u\n", counterLit);
}

void setup() {
  Serial.begin(115200);  // нативный USB CDC, скорость не важна
  FastLED.addLeds<WS2812B, kLedPin, RGB>(out, kNumLeds);
  FastLED.setBrightness(brightness);
  FastLED.setMaxPowerInVoltsAndMilliamps(kPowerVolts, kPowerMilliamps);
  FastLED.clear(true);

  Serial.println();
  Serial.println("=== P1: тест LED-ленты (этап 1) ===");
  printHelp();
  startEffect(Effect::Red);
}

void loop() {
  handleSerial();
  const uint32_t now = millis();
  if (now - lastFrame < kFrameMs) return;
  lastFrame = now;
  if (counterMode) {
    renderCounter(now);
  } else {
    renderEffect(now);
  }
  remapAndShow();
}
