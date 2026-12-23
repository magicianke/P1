#pragma once
#include <stddef.h>
#include <stdint.h>

// Часы в верхней строке. Своего источника времени у P1 нет (нет RTC с батарейкой,
// GPS и интернета), поэтому время задаётся снаружи командой «time <секунды>» —
// местное время в секундах от 1970-01-01 (без часового пояса):
//   - по Serial (build.ps1 monitor / любой терминал);
//   - автоматически при подключении tools/wifi_log.ps1 (TCP 3333 на сети P1-update).
// Не задано или питание пропадало — показываем «--:--».
namespace clk {

void set(uint32_t localEpoch);
bool valid();
// «14:32» или «--:--»
void hhmm(char* buf, size_t n);
// Минуты с начала суток (для ключа перерисовки), -1 — время не задано
int minuteOfDay();

}  // namespace clk
