#include "notify.h"

#include <Arduino.h>

#include "../board_config.h"
#include "../net/wifi_log.h"
#include "../obd/dtc_text.h"
#include "display.h"
#include "theme.h"
#include "top_bar.h"
#include "ui_data.h"

namespace ui {

namespace {

constexpr int kX = 20, kY = 80, kW = 440, kH = 160;
constexpr int kMaxSeen = 16;
constexpr uint32_t kCheckMs = 300;

LGFX_Sprite s_box(&tft);
uint16_t s_seen[kMaxSeen];
size_t s_nSeen;
bool s_active;
bool s_critical;
uint16_t s_code;
uint32_t s_shownMs;

bool contains(const uint16_t* list, size_t n, uint16_t c) {
  for (size_t i = 0; i < n; i++)
    if (list[i] == c) return true;
  return false;
}

void draw() {
  // Затемнение экрана под уведомлением: чёрная строка через одну (чтения экрана нет — MISO не подключён)
  for (int y = 0; y < 320; y += 2) {
    if (y >= kY && y < kY + kH) {
      tft.drawFastHLine(0, y, kX, TFT_BLACK);
      tft.drawFastHLine(kX + kW, y, 480 - kX - kW, TFT_BLACK);
    } else {
      tft.drawFastHLine(0, y, 480, TFT_BLACK);
    }
  }
  char code[6];
  obd::dtcText(s_code, code);
  const obd::DtcInfo info = obd::dtcInfo(s_code);
  s_box.fillSprite(TFT_BLACK);
  s_box.fillRoundRect(0, 0, kW, kH, 12, lgfx::color565(0x40, 0x08, 0x08));
  for (int i = 0; i < 3; i++) s_box.drawRoundRect(i, i, kW - 2 * i, kH - 2 * i, 12 - i, theme::kBad);
  s_box.fillCircle(42, 46, 22, theme::kBad);
  text(s_box, "!", 42, 46, TFT_WHITE, &fonts::FreeSansBold18pt7b);
  text(s_box, "НОВАЯ ОШИБКА", 82, 30, lgfx::color565(0xFF, 0xC8, 0xC8), theme::fontSmallBold(), textdatum_t::middle_left);
  text(s_box, code, 82, 62, theme::kText, &fonts::FreeSansBold18pt7b, textdatum_t::middle_left);
  char line[96];
  snprintf(line, sizeof(line), "%s: %s", info.node, info.text);
  s_box.setFont(theme::fontSmall());
  if (s_box.textWidth(line) > kW - 40) snprintf(line, sizeof(line), "%s", info.text);
  text(s_box, line, 20, 100, theme::kText, theme::fontSmall(), textdatum_t::middle_left);
  text(s_box, info.hint, 20, 122, info.critical ? theme::kWarn : lgfx::color565(0xFF, 0xA0, 0xA0), theme::fontSmall(),
       textdatum_t::middle_left);
  text(s_box, info.critical ? "нажать — подробно" : "нажать — подробно · само закроется через 10 с", kW / 2, 147,
       theme::kNoData, &fonts::efontKR_12_b);
  s_box.pushSprite(kX, kY);
}

}  // namespace

void notifyBegin() {
  s_box.setPsram(true);
  s_box.setColorDepth(16);
  s_box.createSprite(kW, kH);
}

bool notifyActive() { return s_active; }

void notifyDismiss() { s_active = false; }

void notifyRedraw() {
  if (s_active) draw();
}

void notifyService(uint32_t now) {
  static uint32_t last;
  if (now - last < kCheckMs) return;
  last = now;
  uint16_t codes[kMaxSeen];
  const size_t n = obd::allDtc(obdData(), codes, kMaxSeen);
  topBarSetErrors((int)n);
  // Новые коды; пропавшие (стёрты) забываем, чтобы повтор снова уведомил
  int pick = -1;
  for (size_t i = 0; i < n; i++) {
    if (contains(s_seen, s_nSeen, codes[i])) continue;
    if (pick < 0 || (obd::dtcInfo(codes[i]).critical && !obd::dtcInfo(codes[pick]).critical)) pick = (int)i;
  }
  memcpy(s_seen, codes, n * sizeof(codes[0]));
  s_nSeen = n;
  if (pick < 0) return;
  // Уже висит критичное — некритичное его не заменяет
  const obd::DtcInfo info = obd::dtcInfo(codes[pick]);
  if (s_active && s_critical && !info.critical) return;
  s_code = codes[pick];
  s_critical = info.critical;
  s_active = true;
  s_shownMs = now;
  char code[6], line[64];
  obd::dtcText(s_code, code);
  int len = snprintf(line, sizeof(line), "# P1 new DTC %s%s\n", code, s_critical ? " critical" : "");
  Serial.print(line);
  wifilog::write(line, len);
  draw();
}

NotifyAction notifyLoop(input::Event ev, uint32_t now) {
  if (!s_active) return NotifyAction::None;
  NotifyAction a = NotifyAction::None;
  if (ev == input::Event::Enter || ev == input::Event::Boot) a = NotifyAction::OpenErrors;
  else if (ev == input::Event::Back) a = NotifyAction::Closed;
  else if (!s_critical && now - s_shownMs >= cfg::kNotifyShowMs) a = NotifyAction::Closed;
  if (a != NotifyAction::None) s_active = false;
  return a;
}

}  // namespace ui
