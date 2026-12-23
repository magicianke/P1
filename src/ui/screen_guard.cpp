#include "screen_guard.h"

#include <Arduino.h>

#include "../board_config.h"
#include "../net/wifi_log.h"
#include "controls_screen.h"
#include "display.h"

namespace ui {

static bool s_saver;
static bool s_wipe;
static uint32_t s_wipeEndMs;
static uint32_t s_wipeStepMs;
static uint8_t s_wipeIdx;
static uint32_t s_lastActivity;

static void note(const char* text) {
  char line[64];
  int n = snprintf(line, sizeof(line), "# P1 %s\n", text);
  if (Serial.availableForWrite() >= n) Serial.write(line, n);
  wifilog::write(line, n);
}

bool saverActive() { return s_saver; }

void wipeStart(uint32_t minutes) {
  if (!minutes) {
    if (s_wipe) s_wipeEndMs = millis();  // закончится на следующем проходе guardLoop()
    return;
  }
  s_wipe = true;
  s_saver = false;
  s_wipeEndMs = millis() + minutes * 60000u;
  s_wipeStepMs = 0;
  s_wipeIdx = 0;
  tft.setBrightness(255);
  note("wipe start");
}

bool guardLoop(uint32_t now, bool input, bool bus, bool& woke) {
  woke = false;
  const bool activity = input || bus;
  if (s_wipe) {
    if (input) s_wipeEndMs = now;  // нажатие прерывает стирание
    if ((int32_t)(now - s_wipeEndMs) >= 0) {
      s_wipe = false;
      s_lastActivity = now;
      controlsApplyBrightness();
      note("wipe done");
      woke = true;
      return false;
    }
    if (now - s_wipeStepMs >= cfg::kWipeStepMs) {
      static const uint16_t kColors[] = {TFT_WHITE, TFT_BLACK, TFT_RED, TFT_GREEN, TFT_BLUE, TFT_WHITE, TFT_BLACK,
                                         lgfx::color565(128, 128, 128)};
      s_wipeStepMs = now;
      tft.fillScreen(kColors[s_wipeIdx]);
      s_wipeIdx = (s_wipeIdx + 1) % (sizeof(kColors) / sizeof(kColors[0]));
    }
    return true;
  }

  if (activity) s_lastActivity = now;
  if (s_saver) {
    if (!activity) return true;
    s_saver = false;
    controlsApplyBrightness();
    note("saver off");
    woke = true;
    return false;
  }
  if (cfg::kSaverAfterMs && now - s_lastActivity >= cfg::kSaverAfterMs) {
    s_saver = true;
    tft.fillScreen(TFT_BLACK);
    tft.setBrightness(0);
    note("saver on");
    return true;
  }
  return false;
}

}  // namespace ui
