#pragma once
#include <stdint.h>

#include "../input/buttons.h"

// Уведомление о новой ошибке поверх любого экрана (docs/design/screens.md, img/3).
// Новый код (сохранённый или ожидающий, двигатель или АКПП) — красная рамка, «!», код крупно,
// расшифровка и подсказка «можно ехать / остановиться». Экран под ним затемняется (через строку).
// Некритичные закрываются сами через cfg::kNotifyShowMs, критичные (перегрев, пропуски) — по нажатию.
// После закрытия, пока ошибки есть, в верхней строке значок «⚠ ошибки: N».
namespace ui {

enum class NotifyAction : uint8_t { None, Closed, OpenErrors };

void notifyBegin();
// Из loop() на любом экране: ищет новые коды, при появлении — показывает уведомление
void notifyService(uint32_t now);
bool notifyActive();
// Пока notifyActive(): OK / BOOT — OpenErrors (экран «Системы» → «Ошибки»), «Назад» — Closed;
// Closed и по таймауту. После Closed / OpenErrors экран под уведомлением нужно перерисовать.
NotifyAction notifyLoop(input::Event ev, uint32_t now);
// Убрать уведомление без действия (команда «screen», заставка). Экран под ним перерисовать.
void notifyDismiss();
// Нарисовать уведомление заново (после заставки), если оно ещё активно.
void notifyRedraw();

}  // namespace ui
