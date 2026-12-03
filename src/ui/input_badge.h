#pragma once
#include <stdint.h>

#include "../input/buttons.h"

// Индикатор ввода в углу экрана: точка (на высокой области — плашка «ПУЛЬТ») — состояние пульта в монетнице
// (зелёная — пульт в режиме P1, серая — на Teyes или молчит, красная — ESP-NOW не поднялся),
// рядом на cfg::kBadgeShowMs — значок последнего события (стрелка, OK, назад, экран).
// Без анимации: перерисовывается только при смене показа.
namespace ui {

void badgeBegin();

// Запомнить событие ввода (из loop(), сразу после input::poll()).
void badgeEvent(input::Event ev);

// Нарисовать в области (x, y, w, h), если показ изменился или область сменилась.
void badgeLoop(int16_t x, int16_t y, int16_t w, int16_t h);

// Экран затёр область — перерисовать при следующем badgeLoop().
void badgeInvalidate();

}  // namespace ui
