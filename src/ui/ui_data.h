#pragma once
#include <stdint.h>

#include "../obd/obd.h"

// Данные OBD для экранов: копия из задачи приёма CAN, обновляется не чаще раза в 200 мс.
// Демо-режим (Serial: «demo obd 0|1|2», «demo off») подменяет её выдуманными ответами ECU —
// для проверки экранов «Системы», уведомления и приборки без машины.
namespace ui {

const obd::Data& obdData();
// -1 — выключить демо, 0..2 — шаг obd::fillDemo()
void setObdDemo(int step);
int obdDemo();

}  // namespace ui
