#pragma once
#include <stdint.h>

// Верхняя строка всех экранов (y 0..32): слева название экрана серым и значок «⚠ ошибки: N»
// (после закрытия уведомления, пока ошибки есть), по центру часы, справа плашка пульта
// (ui/input_badge). Перерисовывается только при смене показа.
namespace ui {

constexpr int kTopBarH = 32;

// Звать из xxxLoop() экрана каждый проход
void topBar(const char* name);
// Экран очищен — перерисовать при следующем topBar()
void topBarInvalidate();
// Значок ошибок: 0 — не показывать
void topBarSetErrors(int n);

}  // namespace ui
