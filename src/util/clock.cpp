#include "clock.h"

#include <Arduino.h>
#include <stdio.h>

namespace clk {

static bool s_valid;
static uint32_t s_base;    // местное время в момент s_baseMs, с
static uint32_t s_baseMs;  // millis() при установке

void set(uint32_t localEpoch) {
  s_base = localEpoch;
  s_baseMs = millis();
  s_valid = true;
}

bool valid() { return s_valid; }

int minuteOfDay() {
  if (!s_valid) return -1;
  const uint32_t now = s_base + (millis() - s_baseMs) / 1000;
  return (int)(now % 86400 / 60);
}

void hhmm(char* buf, size_t n) {
  const int m = minuteOfDay();
  if (m < 0) snprintf(buf, n, "--:--");
  else snprintf(buf, n, "%02d:%02d", m / 60, m % 60);
}

}  // namespace clk
