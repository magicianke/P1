#pragma once
#include <stdint.h>

#include "display.h"

// Машина на экране — хэтчбек Subaru Impreza GH по чертежу getoutlines.com (CC BY 4.0,
// подробности — src/ui/car_bitmaps.h, генератор — tools/car_bitmaps/).
// Вид выбирается по открытым дверям (дизайн v1, docs/design/screens.md):
//   всё закрыто            — сбоку справа (нос вправо);
//   открыта левая дверь    — сбоку слева (нос влево), открытая дверь залита красным;
//   открыта правая дверь   — сбоку справа (нос вправо);
//   открыта пятая дверь    — сзади, дверь красная.
// Стоп-сигналы на видах сбоку и сзади горят при нажатом тормозе.
namespace ui {

// Состояние элемента: сигнал не найден в шине / устарел, закрыто, открыто.
enum class Part : uint8_t { Unknown, Closed, Open };

struct CarState {
  Part doorFL = Part::Unknown;  // водительская (левая передняя, левый руль)
  Part doorFR = Part::Unknown;
  Part doorRL = Part::Unknown;
  Part doorRR = Part::Unknown;
  Part trunk = Part::Unknown;   // пятая дверь (хэтчбек)
  Part brake = Part::Unknown;   // Open = педаль нажата (стопы горят)
  // Свет — заготовка: сигналы в шине ещё не найдены (docs/design/screens.md, «Свет на схеме»).
  // Подсветка частей машины для них пока не рисуется: в генераторе нет масок фары, линз и ПТФ.
  Part drl = Part::Unknown;   // ДХО
  Part low = Part::Unknown;   // ближний
  Part high = Part::Unknown;  // дальний
  Part fog = Part::Unknown;   // ПТФ

  uint32_t key() const {
    return (uint32_t)doorFL | (uint32_t)doorFR << 2 | (uint32_t)doorRL << 4 |
           (uint32_t)doorRR << 6 | (uint32_t)trunk << 8 | (uint32_t)brake << 10 |
           (uint32_t)drl << 12 | (uint32_t)low << 14 | (uint32_t)high << 16 | (uint32_t)fog << 18;
  }
};

enum class CarPose : uint8_t { Front, Left, Right, Rear };
// Small — экран «Системы» (сбоку 309×104), Mid — приборка (сбоку 440×148, сзади 199×150), Big — запас (480×162)
enum class CarSize : uint8_t { Small, Mid, Big };

// Какой вид показать. При нескольких открытых — приоритет: левые двери, правые, пятая.
CarPose carPose(const CarState& st);
// Вид сбоку длинный (≈3 : 1) — ему нужна широкая область; спереди/сзади — ≈1,3 : 1.
inline bool carPoseWide(CarPose p) { return p == CarPose::Left || p == CarPose::Right; }

// Подпись к виду: «ДВЕРЬ ВОДИТЕЛЯ», «ПЯТАЯ ДВЕРЬ» и т. п.; nullptr — всё закрыто.
const char* carAlert(const CarState& st);

// Размер картинки вида (для раскладки экрана).
void carSize(CarPose pose, CarSize size, int& w, int& h);

// Красное пятно под узлом на виде сбоку справа: прямоугольник в координатах kSideBig (480×162),
// масштабируется под размер вида. Рисуется под линиями машины.
struct Glow {
  int16_t x0, y0, x1, y1;
  uint16_t color;
};

// Нарисовать вид в спрайт: по центру по горизонтали, сверху на y; glows — пятна (только вид сбоку справа).
void drawCar(LGFX_Sprite& s, const CarState& st, CarPose pose, CarSize size, int y, const Glow* glows = nullptr,
             int nGlows = 0);

}  // namespace ui
