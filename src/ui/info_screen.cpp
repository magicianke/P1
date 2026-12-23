#include "info_screen.h"

#include <stdarg.h>
#include <string.h>

#include "../can/signals.h"
#include "../can/twai_bus.h"
#include "../net/wifi_log.h"
#include "display.h"
#include "top_bar.h"

namespace ui {
namespace {

constexpr int kCols = 40;  // Font0 ×2: 12×16 px на знак, 480×320
constexpr int kRows = 20;
constexpr int kCharW = 12;
constexpr int kRowH = 16;
constexpr uint32_t kRefreshMs = 250;
constexpr uint32_t kChangedMs = 1000;

constexpr uint16_t kGrey = lgfx::color565(90, 90, 90);
constexpr uint16_t kLabel = lgfx::color565(150, 150, 150);
constexpr uint16_t kWhite = TFT_WHITE;
constexpr uint16_t kGreen = TFT_GREEN;
constexpr uint16_t kYellow = TFT_YELLOW;
constexpr uint16_t kCyan = TFT_CYAN;
constexpr uint16_t kRed = TFT_RED;
constexpr uint16_t kOrange = TFT_ORANGE;

struct Cell {
  char c;
  uint16_t col;
  bool operator!=(const Cell& o) const { return c != o.c || col != o.col; }
};

Cell s_cur[kRows][kCols];
Cell s_prev[kRows][kCols];
bool s_valid[kRows];
LGFX_Sprite s_row(&tft);
canbus::IdEntry s_ids[canbus::kMaxIds];
size_t s_n;
uint32_t s_now;

// Строка экрана: печать с цветом слева направо
struct Line {
  int r;
  int x = 0;
  explicit Line(int row, bool clear = true) : r(row) {
    if (clear)
      for (int i = 0; i < kCols; i++) s_cur[r][i] = {' ', kWhite};
  }
  Line& put(uint16_t col, const char* fmt, ...) __attribute__((format(printf, 3, 4))) {
    char buf[kCols + 1];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    for (const char* p = buf; *p && x < kCols; p++) s_cur[r][x++] = {*p, col};
    return *this;
  }
  Line& at(int col) {
    x = col < kCols ? col : kCols;
    return *this;
  }
};

const canbus::IdEntry* find(uint32_t id) {
  for (size_t i = 0; i < s_n; i++)
    if (!s_ids[i].ext && s_ids[i].id == id) return &s_ids[i];
  return nullptr;
}

bool fresh(const canbus::IdEntry* e) { return e && s_now - e->last_ms <= sig::kStaleMs; }

// Байт i кадра id или -1, если кадров нет или они устарели
int byteOf(uint32_t id, int i) {
  const canbus::IdEntry* e = find(id);
  return fresh(e) && i < e->dlc ? e->data[i] : -1;
}

// Подпись серым и значение байта в hex
void hexVal(Line& l, const char* label, int v) {
  l.put(kLabel, "%s", label);
  if (v < 0) l.put(kGrey, "-- ");
  else l.put(kWhite, "%02X ", v);
}

// Подпись и бит (0/1), on — цвет единицы
void bitVal(Line& l, const char* label, int v, uint8_t mask, uint16_t on = kGreen) {
  l.put(kLabel, "%s", label);
  if (v < 0) l.put(kGrey, "- ");
  else l.put((v & mask) ? on : kWhite, "%d ", (v & mask) ? 1 : 0);
}

void fmtUptime(char* buf, size_t n, uint32_t ms) {
  uint32_t s = ms / 1000;
  snprintf(buf, n, "%lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60),
           (unsigned long)(s % 60));
}

void fmtBytes(char* buf, size_t n, uint32_t b) {
  if (b >= 10u * 1024 * 1024) snprintf(buf, n, "%luM", (unsigned long)(b >> 20));
  else if (b >= 1024 * 1024) snprintf(buf, n, "%lu.%luM", (unsigned long)(b >> 20), (unsigned long)((b % (1u << 20)) * 10 >> 20));
  else snprintf(buf, n, "%luk", (unsigned long)(b >> 10));
}

const char* selText(int code) {
  switch (code) {
    case sig::kSelectorCodeP: return "P";
    case sig::kSelectorCodeR: return "R";
    case sig::kSelectorCodeN: return "N";
    case sig::kSelectorCodeD: return "D";
    case sig::kSelectorCodeBetween: return "~";
    default: return "?";
  }
}

void build() {
  const canbus::Stats cs = canbus::stats();
  const wifilog::Stats ws = wifilog::stats();
  char t1[16], t2[16];

  // Строки 0–1 — под верхней строкой экрана (ui/top_bar)
  // 4: время работы и запросы OBD
  {
    Line l(4);
    fmtUptime(t1, sizeof(t1), s_now);
    l.put(kLabel, "UP ").put(kWhite, "%s ", t1).put(kLabel, "OBD ");
    const canbus::ObdStatus os = canbus::obdStatus();
    if (!os.requested) l.put(kGrey, "off");
    else if (os.lockout) l.put(kRed, "LOCKOUT");
    else if (os.busError) l.put(kOrange, "BUSERR");
    else l.put(os.active ? kGreen : kOrange, os.active ? "on " : "wait ").put(kWhite, "tx:%lu", (unsigned long)os.tx);
  }

  // 2: шина
  {
    Line l(2);
    l.put(kLabel, "CAN ").put(cs.running ? kGreen : kRed, "%lufr/s ", (unsigned long)cs.rx_per_sec);
    l.put(kWhite, "ids:%u ", (unsigned)s_n);
    const bool bad = cs.rx_missed || cs.bus_errors || cs.ids_overflow;
    l.put(bad ? kOrange : kGrey, "miss:%lu err:%lu ovf:%lu", (unsigned long)cs.rx_missed,
          (unsigned long)cs.bus_errors, (unsigned long)cs.ids_overflow);
  }

  // 3: Wi-Fi-лог
  {
    Line l(3);
    l.put(kLabel, "WIFI ");
    if (!ws.running) {
      l.put(cfg::kWifiLog ? kRed : kGrey, cfg::kWifiLog ? "AP FAILED" : "off");
    } else {
      fmtBytes(t1, sizeof(t1), ws.sent);
      fmtBytes(t2, sizeof(t2), ws.buffered);
      l.put(ws.stations ? kGreen : kGrey, "sta:%u ", ws.stations);
      l.put(ws.client ? kGreen : kOrange, ws.client ? "LOG " : "nolog ");
      l.put(kWhite, "%s ", t1).put(kLabel, "buf ").put(kWhite, "%s ", t2);
      l.put(ws.dropped ? kOrange : kGrey, "dr:%lu", (unsigned long)ws.dropped);
    }
  }

  // 5: обороты, ОЖ, вторая температура (0x422 B5 − 40, гипотеза)
  {
    Line l(5);
    const sig::DashState st = canbus::dash();
    l.put(kLabel, "RPM ");
    if (st.rpm.fresh(s_now)) l.put(kWhite, "%-5u ", st.rpm.v);
    else l.put(kGrey, "--    ");
    l.put(kLabel, "COOL ");
    if (st.coolant_c.fresh(s_now)) {
      int c = st.coolant_c.v;
      l.put(c > sig::kCoolantHotC ? kRed : c < sig::kCoolantColdC ? kCyan : kWhite, "%4dC ", c);
    } else {
      l.put(kGrey, "  -- ");
    }
    int t = byteOf(0x422, 5);
    l.put(kLabel, "T2? ");
    if (t < 0) l.put(kGrey, "--");
    else l.put(kWhite, "%dC", t - 40);
  }

  // 6: селектор (0x422 B2), передача (0x420 B1), передача включена (0x420 B2 & 0x80), 0x420 B3
  {
    Line l(6);
    int sel = byteOf(sig::kSelectorId, sig::kSelectorByte);
    l.put(kLabel, "SEL ");
    if (sel < 0) l.put(kGrey, "--   ");
    else l.put(kWhite, "%s/%02X ", selText(sel), sel);
    hexVal(l, "GEAR ", byteOf(0x420, 1));
    bitVal(l, "ENG ", byteOf(0x420, 2), 0x80);
    hexVal(l, "420B3 ", byteOf(0x420, 3));
  }

  // 7: педаль газа (0x410 B1), педаль отпущена (0x410 B7 & 0xC0), нагрузка (B4), воздух (B2), режим (B3)
  {
    Line l(7);
    hexVal(l, "THR ", byteOf(0x410, 1));
    int b7 = byteOf(0x410, 7);
    l.put(kLabel, "IDL ");
    if (b7 < 0) l.put(kGrey, "- ");
    else l.put(kWhite, "%d ", (b7 & 0xC0) == 0xC0 ? 1 : 0);
    hexVal(l, "LD ", byteOf(0x410, 4));
    hexVal(l, "AIR ", byteOf(0x410, 2));
    hexVal(l, "M ", byteOf(0x410, 3));
  }

  // 8: тормоз, водительская дверь, P (0x620 B2 & 0x04), ГУР (0x410 B7 & 0x08), вентилятор? (0x600 B2 & 0x01)
  {
    Line l(8);
    const sig::DashState st = canbus::dash();
    l.put(kLabel, "BRK ");
    if (st.brake.fresh(s_now)) l.put(st.brake.v ? kRed : kWhite, "%d ", st.brake.v ? 1 : 0);
    else l.put(kGrey, "- ");
    l.put(kLabel, "DOOR ");
    if (st.door_open.fresh(s_now)) l.put(st.door_open.v ? kRed : kWhite, st.door_open.v ? "OPEN " : "shut ");
    else l.put(kGrey, "--   ");
    bitVal(l, "P ", byteOf(0x620, 2), 0x04);
    bitVal(l, "PS ", byteOf(0x410, 7), 0x08);
    bitVal(l, "FAN ", byteOf(0x600, 2), 0x01);
  }

  // 9: прочие кандидаты: 0x420 B4, 0x412 B1/B2/B7, 0x422 B0, 0x620 B2 целиком
  {
    Line l(9);
    hexVal(l, "420B4 ", byteOf(0x420, 4));
    hexVal(l, "412:", byteOf(0x412, 1));
    l.x--;
    l.put(kLabel, "/");
    hexVal(l, "", byteOf(0x412, 2));
    l.x--;
    l.put(kLabel, "/");
    hexVal(l, "", byteOf(0x412, 7));
    hexVal(l, "422B0 ", byteOf(0x422, 0));
    hexVal(l, "620B2 ", byteOf(0x620, 2));
  }

  // 10: заголовок сырых байтов
  Line(10).put(kGrey, "-- ID:B0..B7 ").put(kYellow, "chg<1s ").put(kGrey, "--------------------");

  // 11..19: все ID по два в строке, «410:0011223344556677»
  const int slots = (kRows - 11) * 2;
  for (int r = 11; r < kRows; r++) Line clear(r);
  for (int i = 0; i < slots && i < (int)s_n; i++) {
    const canbus::IdEntry& e = s_ids[i];
    Line l(11 + i / 2, false);  // строки уже очищены выше, в одной строке два ID
    l.at(i % 2 ? 20 : 0);
    const bool fr = fresh(&e);
    if (e.ext) l.put(fr ? kCyan : kGrey, "%lX:", (unsigned long)(e.id & 0xFFF));
    else l.put(fr ? kCyan : kGrey, "%03lX:", (unsigned long)e.id);
    for (uint8_t b = 0; b < e.dlc && b < 8; b++) {
      bool chg = e.changed_ms[b] && s_now - e.changed_ms[b] < kChangedMs;
      l.put(!fr ? kGrey : chg ? kYellow : kWhite, "%02X", e.data[b]);
    }
  }
  if ((int)s_n > slots) {
    Line l(kRows - 1, false);
    l.at(kCols - 6).put(kOrange, "+%u", (unsigned)(s_n - slots));
  }
}

void render() {
  for (int r = 2; r < kRows; r++) {  // 0–1 — верхняя строка экрана
    if (s_valid[r] && memcmp(s_cur[r], s_prev[r], sizeof(s_cur[r])) == 0) continue;
    memcpy(s_prev[r], s_cur[r], sizeof(s_cur[r]));
    s_valid[r] = true;
    s_row.fillSprite(TFT_BLACK);
    for (int x = 0; x < kCols; x++) {
      const Cell& c = s_cur[r][x];
      if (c.c == ' ') continue;
      s_row.setTextColor(c.col);
      s_row.setCursor(x * kCharW, 0);
      s_row.print(c.c);
    }
    s_row.pushSprite(0, r * kRowH);
  }
}

}  // namespace

void infoBegin() {
  s_row.setColorDepth(16);
  s_row.createSprite(kCols * kCharW, kRowH);
  s_row.setFont(&fonts::Font0);
  s_row.setTextSize(2);
}

void infoEnter() {
  tft.fillScreen(TFT_BLACK);
  topBarInvalidate();
  memset(s_valid, 0, sizeof(s_valid));
}

void infoLoop(input::Event) {
  static uint32_t lastDraw;
  s_now = millis();
  topBar("ИНФО");
  bool first = false;
  for (int r = 2; r < kRows; r++) first |= !s_valid[r];
  if (!first && s_now - lastDraw < kRefreshMs) return;
  lastDraw = s_now;
  s_n = canbus::snapshot(s_ids, canbus::kMaxIds);
  build();
  render();
}

}  // namespace ui
