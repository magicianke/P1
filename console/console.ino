// Пульт в монетнице Subaru Impreza GH (Проект 2).
// Шаг 3: два режима — Teyes (USB HID, порт «USB» → магнитола) и P1 (экран на козырьке, ESP-NOW).
// Раскладка — src/keymap.h, пины — src/board_config.h, протокол P1 — src/p1_proto.h и docs/console.md.
//
// Долгое нажатие кнопки 2 (≥1 с) — переключить режим P1 / TEYES (сохраняется в NVS).
// Долгое нажатие кнопки 1 (≥1 с) — вкл/выкл режим сниффера (на OLED видно, что ушло).
#include <Arduino.h>
#include <Preferences.h>
#include <U8g2lib.h>
#include <WiFi.h>
#include <Wire.h>

#include "src/board_config.h"
#include "src/hid_out.h"
#include "src/input.h"
#include "src/keymap.h"
#include "src/ota_update.h"
#include "src/p1_link.h"

namespace {

U8G2_SSD1306_128X64_NONAME_F_HW_I2C oled(cfg::kOledRotate180 ? U8G2_R2 : U8G2_R0, U8X8_PIN_NONE);
bool s_oledOk = false;
Preferences s_prefs;

enum class Mode : uint8_t { Teyes = 0, P1 = 1 };
Mode s_mode = Mode::Teyes;

// --- Журнал отправленного (для экрана и сниффера) ---
struct Sent {
    char big[24];    // крупно на основном экране
    char line[40];   // строка сниффера (кириллица в UTF-8 — 2 байта на букву)
    bool ok;         // false — не ушло (нет USB / ошибка ESP-NOW)
    uint32_t ms;
};
constexpr int kLogSize = 4;
Sent s_log[kLogSize];
int s_logCount = 0;

bool s_sniffer = false;
bool s_dirty = true;

// --- Состояние логики ---
bool s_pushHeld = false;
bool s_pushRotated = false;          // во время удержания нажатия крутили энкодер
uint32_t s_btnDownMs[2] = {};
bool s_btnLongDone[2] = {};
int s_p1EncPending = 0;              // щелчки энкодера для P1, копятся за проход loop
bool s_p1EncPush = false;
char s_note[24] = "";                // служебное сообщение (смена режима, сниффер)
uint32_t s_noteMs = 0;

void record(const char* big, const char* line, bool ok) {
    for (int i = kLogSize - 1; i > 0; --i) s_log[i] = s_log[i - 1];
    Sent& s = s_log[0];
    snprintf(s.big, sizeof s.big, "%s", big);
    snprintf(s.line, sizeof s.line, "%c%s", ok ? ' ' : '!', line);
    s.ok = ok;
    s.ms = millis();
    if (s_logCount < kLogSize) ++s_logCount;
    Serial.printf("[%9.3f] %s%s\n", s.ms / 1000.0f, line, ok ? "" : "  (НЕ ушло)");
    s_dirty = true;
}

void note(const char* text) {
    snprintf(s_note, sizeof s_note, "%s", text);
    s_noteMs = millis();
    Serial.printf("[%9.3f] %s\n", millis() / 1000.0f, text);
    s_dirty = true;
}

// ---------- Режим Teyes: USB HID ----------
enum class How : uint8_t { Press, Release, Tap };

void hidSend(const keymap::Action& a, How how) {
    if (a.kind == keymap::Kind::None) return;
    const bool ok = how == How::Press ? hid_out::press(a) : how == How::Release ? hid_out::release(a) : hid_out::tap(a);
    const char sign = how == How::Press ? '+' : how == How::Release ? '-' : '*';
    char line[40];
    snprintf(line, sizeof line, "%s %04X%c%s", a.kind == keymap::Kind::Key ? "KB" : "CC", a.code, sign, a.name);
    record(a.name, line, ok);
}

// ---------- Режим P1: ESP-NOW ----------
void p1Key(input::Key k, p1proto::KeyState st) {
    const keymap::P1Action& a = keymap::kP1Keys[k];
    const bool ok = p1_link::sendKey(static_cast<p1proto::Key>(a.key), st);
    const char sign = st == p1proto::kPress ? '+' : st == p1proto::kRelease ? '-' : '*';
    char line[40];
    snprintf(line, sizeof line, "P1 K%u%c%s #%u", a.key, sign, a.name, p1_link::lastSeq());
    record(a.name, line, ok);
}

void p1FlushEncoder() {
    if (s_p1EncPending == 0) return;
    const int8_t d = static_cast<int8_t>(constrain(s_p1EncPending, -127, 127));
    s_p1EncPending = 0;
    const bool ok = p1_link::sendEncoder(d, s_p1EncPush);
    char big[24], line[40];
    snprintf(big, sizeof big, "ЭНК%s %+d", s_p1EncPush ? "*" : "", d);
    snprintf(line, sizeof line, "P1 E%+d%s #%u", d, s_p1EncPush ? " наж" : "", p1_link::lastSeq());
    record(big, line, ok);
}

// ---------- Обновление прошивки по Wi-Fi ----------
void startOta(const char* why) {
    const ota::Config c{cfg::kOtaSsid, cfg::kOtaPassword, cfg::kEspNowChannel, "P2", cfg::kOtaTimeoutMs};
    const bool ok = ota::start(c);
    Serial.printf("[%9.3f] OTA (%s): %s, Wi-Fi %s, http://192.168.4.1/\n", millis() / 1000.0f, why,
                  ok ? "ждёт прошивку" : "НЕ запустился", cfg::kOtaSsid);
    s_dirty = true;
}

// Экран режима обновления: крупно что происходит, ниже сеть
void drawOta() {
    oled.setDrawColor(1);
    oled.drawBox(0, 0, 128, 22);
    oled.setDrawColor(0);
    oled.setFont(u8g2_font_10x20_t_cyrillic);
    const char* title = "ОБНОВЛЕНИЕ";
    oled.drawUTF8((128 - oled.getUTF8Width(title)) / 2, 18, title);
    oled.setDrawColor(1);
    oled.setFont(u8g2_font_6x12_t_cyrillic);
    char line[32];
    switch (ota::state()) {
        case ota::State::Waiting: snprintf(line, sizeof line, "Wi-Fi %s", cfg::kOtaSsid); break;
        case ota::State::Receiving: snprintf(line, sizeof line, "принято %lu КБ", (unsigned long)(ota::receivedBytes() / 1024)); break;
        case ota::State::Done: snprintf(line, sizeof line, "готово, перезагрузка"); break;
        case ota::State::Error: snprintf(line, sizeof line, "ош.: %s", ota::lastError()); break;
        default: line[0] = 0; break;
    }
    oled.drawUTF8(0, 38, line);
    oled.drawUTF8(0, 52, "192.168.4.1");
    oled.drawUTF8(0, 64, "build.ps1 ota");
}

// ---------- Команды с экрана P1 → магнитола (USB HID) ----------
void handleP1Commands() {
    p1proto::Command cmd;
    int8_t steps;
    while (p1_link::pollCommand(cmd, steps)) {
        if (cmd == p1proto::kCmdConsoleOta) {
            startOta("с экрана P1");
            continue;
        }
        if (steps == 0) continue;
        const bool up = steps > 0;
        const keymap::Action* a = nullptr;
        if (cmd == p1proto::kCmdTeyesBrightness) a = up ? &keymap::kTeyesBrightUp : &keymap::kTeyesBrightDown;
        else if (cmd == p1proto::kCmdTeyesVolume) a = up ? &keymap::kTeyesVolUp : &keymap::kTeyesVolDown;
        else if (cmd == p1proto::kCmdTeyesTrack) a = up ? &keymap::kTeyesTrackNext : &keymap::kTeyesTrackPrev;
        else if (cmd == p1proto::kCmdTeyesMute) a = &keymap::kTeyesMute;
        if (!a) continue;
        // Шаг = одно нажатие; ограничение — чтобы сбойный пакет не «выкрутил» всё сразу.
        // Звук — всегда одно нажатие (переключатель).
        const int n = cmd == p1proto::kCmdTeyesMute ? 1 : min(abs(static_cast<int>(steps)), 10);
        bool ok = true;
        for (int i = 0; i < n; ++i) ok = hid_out::tap(*a) && ok;
        char big[24], line[40];
        snprintf(big, sizeof big, "%s x%d", a->name, n);
        snprintf(line, sizeof line, "P1>CC %04X x%d %s", a->code, n, a->name);
        record(big, line, ok);
    }
}

// ---------- Общая логика ----------
void setMode(Mode m, bool save) {
    if (s_mode == Mode::Teyes && m != Mode::Teyes) hid_out::releaseAll();
    s_mode = m;
    if (save) s_prefs.putUChar("mode", static_cast<uint8_t>(m));
    p1_link::sendMode(m == Mode::P1);
    note(m == Mode::P1 ? "Режим: P1" : "Режим: TEYES");
}

void onLongPress(int btn) {
    if (btn == 0) {
        s_sniffer = !s_sniffer;
        note(s_sniffer ? "Сниффер ВКЛ" : "Сниффер ВЫКЛ");
    } else {
        setMode(s_mode == Mode::Teyes ? Mode::P1 : Mode::Teyes, true);
    }
}

// Направления: нажато / отпущено. Медиа-код (трек и т.п.) — одно нажатие при наклоне:
// удержание медиа-клавиши плеер мог бы понять как перемотку или серию переключений.
void dirEvent(input::Key k, bool press) {
    if (s_mode == Mode::Teyes) {
        const keymap::Action& a = keymap::kKeys[k];
        if (a.kind == keymap::Kind::Consumer) {
            if (press) hidSend(a, How::Tap);
        } else {
            hidSend(a, press ? How::Press : How::Release);
        }
    } else {
        p1Key(k, press ? p1proto::kPress : p1proto::kRelease);
    }
}

// Одиночное нажатие (Enter / Назад / Домой).
void clickEvent(input::Key k) {
    if (s_mode == Mode::Teyes) hidSend(keymap::kKeys[k], How::Tap);
    else p1Key(k, p1proto::kClick);
}

void encoderEvent(int8_t delta) {
    if (s_pushHeld) s_pushRotated = true;
    if (s_mode == Mode::Teyes) {
        const keymap::Action& a = s_pushHeld ? (delta > 0 ? keymap::kPushEncCw : keymap::kPushEncCcw)
                                             : (delta > 0 ? keymap::kEncCw : keymap::kEncCcw);
        hidSend(a, How::Tap);
    } else {
        if (s_p1EncPending != 0 && s_p1EncPush != s_pushHeld) p1FlushEncoder();
        s_p1EncPush = s_pushHeld;
        s_p1EncPending += delta;
    }
}

void handleEvent(const input::Event& ev) {
    using input::EvType;
    if (ev.type == EvType::Encoder) {
        encoderEvent(ev.delta);
        return;
    }
    const bool press = ev.type == EvType::Press;
    switch (ev.key) {
        case input::kUp:
        case input::kRight:
        case input::kDown:
        case input::kLeft:
            dirEvent(ev.key, press);
            break;
        case input::kPush:
            if (press) {
                s_pushHeld = true;
                s_pushRotated = false;
            } else {
                s_pushHeld = false;
                if (!s_pushRotated) clickEvent(input::kPush);
            }
            break;
        case input::kBtn1:
        case input::kBtn2: {
            const int b = ev.key == input::kBtn1 ? 0 : 1;
            if (press) {
                s_btnDownMs[b] = ev.ms;
                s_btnLongDone[b] = false;
            } else if (!s_btnLongDone[b]) {
                clickEvent(ev.key);
            }
            break;
        }
        default:
            break;
    }
}

// Долгие нажатия срабатывают по удержанию, не дожидаясь отпускания.
void checkLongPress() {
    const uint8_t m = input::pressedMask();
    const input::Key keys[2] = {input::kBtn1, input::kBtn2};
    for (int b = 0; b < 2; ++b) {
        if (((m >> keys[b]) & 1u) && !s_btnLongDone[b] && millis() - s_btnDownMs[b] >= keymap::kLongPressMs) {
            s_btnLongDone[b] = true;
            onLongPress(b);
        }
    }
}

// ---------- Экран ----------
const char* modeName() { return s_mode == Mode::P1 ? "P1" : "TEYES"; }

// Справа внизу/вверху: состояние канала текущего режима.
void linkStatus(char* buf, size_t n) {
    if (s_mode == Mode::Teyes) snprintf(buf, n, "%s", hid_out::connected() ? "USB ок" : "USB нет");
    else if (!p1_link::ready()) snprintf(buf, n, "ESP-NOW ош.");
    else snprintf(buf, n, "#%u", p1_link::lastSeq());
}

void drawNormal() {
    // Крупная плашка режима во всю ширину.
    oled.setDrawColor(1);
    oled.drawBox(0, 0, 128, 22);
    oled.setDrawColor(0);
    oled.setFont(u8g2_font_10x20_t_cyrillic);
    oled.drawUTF8((128 - oled.getUTF8Width(modeName())) / 2, 18, modeName());
    oled.setDrawColor(1);

    const uint32_t now = millis();
    if (s_noteMs && now - s_noteMs < 2000) {
        oled.setFont(u8g2_font_6x12_t_cyrillic);
        oled.drawUTF8((128 - oled.getUTF8Width(s_note)) / 2, 40, s_note);
    } else if (s_logCount) {
        oled.drawUTF8((128 - oled.getUTF8Width(s_log[0].big)) / 2, 44, s_log[0].big);
    } else {
        oled.setFont(u8g2_font_6x12_t_cyrillic);
        oled.drawUTF8(10, 40, "жду нажатий...");
    }

    oled.setFont(u8g2_font_6x12_t_cyrillic);
    char st[16];
    linkStatus(st, sizeof st);
    oled.drawUTF8(128 - oled.getUTF8Width(st), 62, st);
    if (s_mode == Mode::Teyes && !hid_out::connected()) {
        oled.drawUTF8(0, 62, "кабель USB");
    } else if (s_logCount) {
        char buf[24];
        snprintf(buf, sizeof buf, "%s %.0fс", s_log[0].ok ? "ушло" : "НЕ ушло", (now - s_log[0].ms) / 1000.0f);
        oled.drawUTF8(0, 62, buf);
    }
}

void drawSniffer() {
    oled.setFont(u8g2_font_6x12_t_cyrillic);
    char title[24];
    snprintf(title, sizeof title, "СНИФ %s", modeName());
    const int w = oled.getUTF8Width(title) + 6;
    oled.setDrawColor(1);
    oled.drawBox(0, 0, w, 14);
    oled.setDrawColor(0);
    oled.drawUTF8(3, 11, title);
    oled.setDrawColor(1);
    char st[16];
    linkStatus(st, sizeof st);
    oled.drawUTF8(128 - oled.getUTF8Width(st), 11, st);

    if (!s_logCount) {
        oled.drawUTF8(0, 30, "жму - покажу код");
        oled.drawUTF8(0, 44, "К1 долго - выход");
        return;
    }
    for (int i = 0; i < s_logCount; ++i) oled.drawUTF8(0, 26 + i * 12, s_log[i].line);
}

void draw() {
    oled.clearBuffer();
    oled.setFontMode(1);
    if (ota::state() != ota::State::Off) drawOta();
    else s_sniffer ? drawSniffer() : drawNormal();
    oled.sendBuffer();
}

uint8_t findOled() {
    for (uint8_t addr : {0x3C, 0x3D}) {
        Wire.beginTransmission(addr);
        if (Wire.endTransmission() == 0) return addr;
    }
    return 0;
}

}  // namespace

void setup() {
    Serial.begin(cfg::kSerialBaud);
    Serial.println();
    Serial.println("=== Пульт P2: шаг 3, режимы TEYES / P1 ===");

    Wire.begin(cfg::kPinOledSda, cfg::kPinOledScl, cfg::kOledI2cHz);
    if (const uint8_t addr = findOled()) {
        oled.setI2CAddress(addr << 1);
        oled.setBusClock(cfg::kOledI2cHz);
        s_oledOk = oled.begin();
        oled.enableUTF8Print();
    } else {
        Serial.println("OLED НЕ найден (0x3C/0x3D)");
    }

    hid_out::begin();
    if (p1_link::begin()) {
        Serial.printf("ESP-NOW: канал %u, MAC пульта %s\n", cfg::kEspNowChannel, WiFi.macAddress().c_str());
    } else {
        Serial.println("ESP-NOW НЕ поднялся — режим P1 работать не будет");
    }

    s_prefs.begin("console", false);
    const uint8_t saved = s_prefs.getUChar("mode", 0);
    setMode(saved == 1 ? Mode::P1 : Mode::Teyes, false);

    input::begin();

    // Кнопки 1+2 зажаты при включении — режим обновления (запасной способ, если P1 недоступен)
    if (digitalRead(cfg::kPinBtn1) == LOW && digitalRead(cfg::kPinBtn2) == LOW) startOta("кнопки 1+2 при включении");
}

void loop() {
    static uint32_t lastDraw = 0;
    static bool lastUsb = false;

    input::Event ev;
    // Во время обновления ввод не обрабатываем: зажатые при включении кнопки 1+2
    // не должны сработать как долгие нажатия (сниффер, смена режима)
    const bool otaOn = ota::state() != ota::State::Off;
    while (input::poll(ev)) if (!otaOn) handleEvent(ev);
    ota::loop();
    handleP1Commands();
    p1FlushEncoder();  // щелчки, накопленные за проход (в т.ч. пока рисовался кадр), — одним пакетом
    if (!otaOn) checkLongPress();

    const bool usb = hid_out::connected();
    if (usb != lastUsb) {
        lastUsb = usb;
        Serial.printf("[%9.3f] USB %s\n", millis() / 1000.0f, usb ? "подключён" : "отключён");
        s_dirty = true;
    }

    // Перерисовка при изменениях и раз в 500 мс (тикают «с назад» и подсказки), не чаще 25 Гц.
    const uint32_t now = millis();
    if (s_oledOk && now - lastDraw >= 40 && (s_dirty || now - lastDraw >= 500)) {
        lastDraw = now;
        s_dirty = false;
        draw();
    }
    vTaskDelay(1);
}
