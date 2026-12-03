#pragma once
#include <stdint.h>

#include "display.h"

// Машина на экране — хэтчбек Subaru Impreza GH по чертежу getoutlines.com (CC BY 4.0,
// подробности — src/ui/car_bitmaps.h, генератор — tools/car_bitmaps/).
// Вид выбирается по открытым дверям:
//   всё закрыто            — спереди;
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

  uint32_t key() const {
    return (uint32_t)doorFL | (uint32_t)doorFR << 2 | (uint32_t)doorRL << 4 |
           (uint32_t)doorRR << 6 | (uint32_t)trunk << 8 | (uint32_t)brake << 10;
  }
};

enum class CarPose : uint8_t { Front, Left, Right, Rear };
enum class CarSize : uint8_t { Small, Big };  // Small — приборка в движении, Big — на парковке

// Какой вид показать. При нескольких открытых — приоритет: левые двери, правые, пятая.
CarPose carPose(const CarState& st);
// Вид сбоку длинный (≈3 : 1) — ему нужна широкая область; спереди/сзади — ≈1,3 : 1.
inline bool carPoseWide(CarPose p) { return p == CarPose::Left || p == CarPose::Right; }

// Подпись к виду: «ДВЕРЬ ВОДИТЕЛЯ», «ПЯТАЯ ДВЕРЬ» и т. п.; nullptr — всё закрыто.
const char* carAlert(const CarState& st);

// Размер картинки вида (для раскладки экрана).
void carSize(CarPose pose, CarSize size, int& w, int& h);

// Нарисовать вид в спрайт: по центру по горизонтали, сверху на y.
void drawCar(LGFX_Sprite& s, const CarState& st, CarPose pose, CarSize size, int y);

}  // namespace ui
