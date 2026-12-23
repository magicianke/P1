#include "car_view.h"

#include "car_bitmaps.h"

namespace ui {

using carbmp::CarBitmap;

// Палитры по яркости линии 0..15: фон → цвет линии
struct Palette {
  uint16_t c[16];
};

static constexpr uint16_t lerp565(uint8_t r0, uint8_t g0, uint8_t b0, uint8_t r1, uint8_t g1,
                                  uint8_t b1, int t) {
  return lgfx::color565(r0 + (r1 - r0) * t / 15, g0 + (g1 - g0) * t / 15, b0 + (b1 - b0) * t / 15);
}

static Palette makePalette(uint8_t r0, uint8_t g0, uint8_t b0, uint8_t r1, uint8_t g1, uint8_t b1) {
  Palette p{};
  for (int i = 0; i < 16; i++) p.c[i] = lerp565(r0, g0, b0, r1, g1, b1, i);
  return p;
}

static const Palette& palBody() {
  static const Palette p = makePalette(0, 0, 0, 200, 200, 200);  // серые линии на чёрном
  return p;
}
static const Palette& palOpen() {
  static const Palette p = makePalette(150, 0, 0, 255, 235, 235);  // открытая часть: красная заливка
  return p;
}
static const Palette& palTailOn() {
  static const Palette p = makePalette(200, 0, 0, 255, 120, 120);  // стоп-сигнал горит
  return p;
}

// part — номер части на картинке (carbmp::PartId), open — битовая маска открытых частей
static void blit(LGFX_Sprite& s, const CarBitmap& b, int x0, int y0, bool mirror, uint8_t open,
                 bool brake) {
  const Palette& body = palBody();
  const Palette& opened = palOpen();
  const Palette& tail = palTailOn();
  for (int y = 0; y < b.h; y++) {
    const uint8_t* row = b.px + y * b.w;
    for (int x = 0; x < b.w; x++) {
      const uint8_t v = row[mirror ? b.w - 1 - x : x];
      const uint8_t lv = v & 0x0F, part = (v >> 4) & 0x07;
      const Palette* p = &body;
      if (part && (open & (1u << part))) p = &opened;
      else if (part == carbmp::kTail && brake) p = &tail;
      if (lv == 0 && p == &body) continue;  // фон спрайта уже чёрный
      s.drawPixel(x0 + x, y0 + y, p->c[lv]);
    }
  }
}

static const CarBitmap& bitmap(CarPose pose, CarSize size) {
  switch (pose) {
    case CarPose::Left:
    case CarPose::Right:
      return size == CarSize::Big ? carbmp::kSideBig : size == CarSize::Mid ? carbmp::kSideMid : carbmp::kSideSmall;
    case CarPose::Rear:
      return size == CarSize::Big ? carbmp::kRearBig : size == CarSize::Mid ? carbmp::kRearMid : carbmp::kRearSmall;
    case CarPose::Front:
    default: return size == CarSize::Small ? carbmp::kFrontSmall : carbmp::kFrontBig;
  }
}

// Пятно: эллипс, вписанный в прямоугольник (с запасом), от тусклого края к яркому центру.
// Слои — сплошные эллипсы с цветом, затемнённым к краю; без альфа-смешения (спрайт RGB565).
static void drawGlow(LGFX_Sprite& s, const Glow& g, int x0, int y0, float k) {
  const int cx = x0 + (int)((g.x0 + g.x1) * k / 2), cy = y0 + (int)((g.y0 + g.y1) * k / 2);
  const int rx = (int)((g.x1 - g.x0) * k / 2) + 6, ry = (int)((g.y1 - g.y0) * k / 2) + 4;
  const uint8_t r = (g.color >> 11) << 3, gr = ((g.color >> 5) & 0x3F) << 2, b = (g.color & 0x1F) << 3;
  constexpr int kLayers = 8;
  for (int i = 0; i < kLayers; i++) {
    const float f = 1.0f - (float)i / kLayers;          // размер слоя
    const float a = 0.15f + 0.85f * (float)(i + 1) / kLayers;  // яркость слоя
    s.fillEllipse(cx, cy, (int)(rx * f) + 1, (int)(ry * f) + 1, lgfx::color565(r * a, gr * a, b * a));
  }
}

CarPose carPose(const CarState& st) {
  if (st.doorFL == Part::Open || st.doorRL == Part::Open) return CarPose::Left;
  if (st.doorFR == Part::Open || st.doorRR == Part::Open) return CarPose::Right;
  if (st.trunk == Part::Open) return CarPose::Rear;
  return CarPose::Right;  // всё закрыто — вид сбоку (дизайн v1)
}

const char* carAlert(const CarState& st) {
  int n = (st.doorFL == Part::Open) + (st.doorFR == Part::Open) + (st.doorRL == Part::Open) +
          (st.doorRR == Part::Open) + (st.trunk == Part::Open);
  if (n == 0) return nullptr;
  if (n > 1) return "ОТКРЫТО НЕСКОЛЬКО";
  if (st.doorFL == Part::Open) return "ДВЕРЬ ВОДИТЕЛЯ";
  if (st.doorFR == Part::Open) return "ДВЕРЬ ПАССАЖИРА";
  if (st.doorRL == Part::Open) return "ЗАДНЯЯ ЛЕВАЯ";
  if (st.doorRR == Part::Open) return "ЗАДНЯЯ ПРАВАЯ";
  return "ПЯТАЯ ДВЕРЬ";
}

void carSize(CarPose pose, CarSize size, int& w, int& h) {
  const CarBitmap& b = bitmap(pose, size);
  w = b.w;
  h = b.h;
}

void drawCar(LGFX_Sprite& s, const CarState& st, CarPose pose, CarSize size, int y, const Glow* glows,
             int nGlows) {
  const CarBitmap& b = bitmap(pose, size);
  const int x = (s.width() - b.w) / 2;
  if (pose == CarPose::Right)
    for (int i = 0; i < nGlows; i++) drawGlow(s, glows[i], x, y, b.w / 480.0f);
  // Свет (st.drl / low / high / fog) пока не рисуется — нужны маски частей в генераторе
  // (tools/car_bitmaps, docs/design/screens.md, «Свет на схеме»).

  uint8_t open = 0;
  bool mirror = false;
  switch (pose) {
    case CarPose::Left:
      // Картинка — правый борт (нос вправо); левый — зеркально
      mirror = true;
      if (st.doorFL == Part::Open) open |= 1u << carbmp::kFrontDoor;
      if (st.doorRL == Part::Open) open |= 1u << carbmp::kRearDoor;
      break;
    case CarPose::Right:
      if (st.doorFR == Part::Open) open |= 1u << carbmp::kFrontDoor;
      if (st.doorRR == Part::Open) open |= 1u << carbmp::kRearDoor;
      break;
    case CarPose::Rear:
      if (st.trunk == Part::Open) open |= 1u << carbmp::kHatch;
      break;
    case CarPose::Front: break;
  }
  blit(s, b, x, y, mirror, open, st.brake == Part::Open);
}

}  // namespace ui
