#include "ui_data.h"

#include <Arduino.h>

#include "../can/twai_bus.h"

namespace ui {

static obd::Data s_data;  // ~1,5 КБ — статически, не на стеке
static uint32_t s_ms;
static bool s_have;
static int s_demo = -1;

const obd::Data& obdData() {
  const uint32_t now = millis();
  if (s_have && now - s_ms < 200) return s_data;
  s_ms = now;
  s_have = true;
  if (s_demo >= 0) obd::fillDemo(s_data, now, s_demo);
  else canbus::obdSnapshot(s_data);
  return s_data;
}

void setObdDemo(int step) {
  s_demo = step;
  s_have = false;
}

int obdDemo() { return s_demo; }

}  // namespace ui
