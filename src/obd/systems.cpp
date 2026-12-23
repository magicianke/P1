#include "systems.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <initializer_list>
#include <string.h>

namespace sys {

namespace {

// Контекст расчёта одного узла
struct Ctx {
  const obd::Data& d;
  const Input& in;
  Detail* out;

  bool fresh(uint8_t p) const { return d.fresh(p, in.now); }
  int A(uint8_t p) const { return d.A(p); }
  int AB(uint8_t p) const { return d.AB(p); }
  int CD(uint8_t p) const { return d.CD(p); }

  void add(const char* k, Tone t, const char* fmt, ...) __attribute__((format(printf, 4, 5))) {
    if (!out || out->n >= kMaxLines) return;
    Line& l = out->lines[out->n++];
    snprintf(l.k, sizeof(l.k), "%s", k);
    l.t = t;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(l.v, sizeof(l.v), fmt, ap);
    va_end(ap);
  }
  // Параметр по PID: «не поддерж.», «--» или true — значение есть, строку добавит вызывающий
  bool pid(const char* k, uint8_t p) {
    if (d.unsupported(p)) {
      add(k, Tone::Dim, "не поддерж.");
      return false;
    }
    if (!fresh(p)) {
      add(k, Tone::Dim, "--");
      return false;
    }
    return true;
  }
  // Мониторы готовности 01 01: байты A B C D
  uint8_t rd(int i) const { return d.pid[0x01].v[i]; }
  bool monSupported(int byteI, int bit) const { return fresh(0x01) && (rd(byteI) & (1 << bit)); }
  bool monDone(int byteI, int bit) const { return !(rd(byteI) & (1 << bit)); }
  bool hasDtc(uint16_t prefix3) const { return obd::hasDtc(d, prefix3, true); }
  bool alive(const obd::Ecu& e) const { return obd::Data::alive(e, in.now); }
};

St ecuStatus(const Ctx& c, const obd::Ecu& e) {
  if (!c.alive(e)) return St::NoData;
  if (e.nStored) return St::Bad;
  if (e.nPending) return St::Warn;
  return St::Ok;
}

void codes(char* b, size_t n, const uint16_t* list, int cnt) {
  b[0] = 0;
  char t[6];
  for (int i = 0; i < cnt && i < 4; i++) {
    obd::dtcText(list[i], t);
    strncat(b, t, n - strlen(b) - 1);
    strncat(b, " ", n - strlen(b) - 1);
  }
}

void ecuLines(Ctx& c, const obd::Ecu& e) {
  char b[32];
  const bool a = c.alive(e);
  c.add("Блок отвечает", a ? Tone::Ok : Tone::Dim, a ? "да" : "нет");
  if (e.haveStored) c.add("Сохранённых ошибок", e.nStored ? Tone::Bad : Tone::Ok, "%d", e.nStored);
  else c.add("Сохранённых ошибок", Tone::Dim, "--");
  if (e.havePending) c.add("Ожидающих ошибок", e.nPending ? Tone::Warn : Tone::Ok, "%d", e.nPending);
  else c.add("Ожидающих ошибок", Tone::Dim, "--");
  codes(b, sizeof(b), e.stored, e.nStored);
  if (b[0]) c.add("Коды", Tone::Bad, "%s", b);
  codes(b, sizeof(b), e.pending, e.nPending);
  if (b[0]) c.add("Ожидают", Tone::Warn, "%s", b);
}

St nEngine(Ctx& c) {
  St s = ecuStatus(c, c.d.engine);
  if (c.out) {
    ecuLines(c, c.d.engine);
    if (c.pid("Обороты", 0x0C)) c.add("Обороты", Tone::Text, "%d об/мин", c.AB(0x0C) / 4);
    if (c.pid("Нагрузка", 0x04)) c.add("Нагрузка", Tone::Text, "%d %%", c.A(0x04) * 100 / 255);
    if (c.pid("Время работы", 0x1F))
      c.add("Время работы", Tone::Text, "%d:%02d", c.AB(0x1F) / 60, c.AB(0x1F) % 60);
  }
  return s;
}

St nMil(Ctx& c) {
  if (!c.fresh(0x01)) {
    c.add("Лампа Check Engine", Tone::Dim, "--");
    return St::NoData;
  }
  const bool mil = c.rd(0) & 0x80;
  const int cnt = c.rd(0) & 0x7F;
  if (c.out) {
    c.add("Лампа Check Engine", mil ? Tone::Bad : Tone::Ok, mil ? "ГОРИТ" : "не горит");
    c.add("Ошибок по ECU", cnt ? Tone::Bad : Tone::Ok, "%d", cnt);
    if (c.pid("Пробег с лампой", 0x21)) c.add("Пробег с лампой", Tone::Text, "%d км", c.AB(0x21));
    if (c.pid("Время с лампой", 0x4D)) c.add("Время с лампой", Tone::Text, "%d мин", c.AB(0x4D));
  }
  return mil ? St::Bad : St::Ok;
}

St nTcu(Ctx& c) {
  St s = ecuStatus(c, c.d.tcu);
  if (c.out) {
    ecuLines(c, c.d.tcu);
    if (!c.alive(c.d.tcu)) c.add("Примечание", Tone::Dim, "данные АКПП — через SSM");
  }
  return s;
}

St nCool(Ctx& c) {
  if (!c.fresh(0x05)) {
    c.pid("Температура ОЖ", 0x05);
    return St::NoData;
  }
  const int t = c.A(0x05) - 40;
  const St s = t < 60 ? St::Info : t < 105 ? St::Ok : t < 110 ? St::Warn : St::Bad;
  c.add("Температура ОЖ", stTone(s), "%d °C", t);
  c.add("Состояние", stTone(s), t < 60 ? "прогрев" : t < 105 ? "рабочая" : "перегрев");
  return s;
}

St nIntake(Ctx& c) {
  const St s = c.fresh(0x0F) ? (c.A(0x0F) - 40 > 60 ? St::Warn : St::Ok) : St::NoData;
  if (c.out) {
    if (c.pid("Воздух на впуске", 0x0F)) c.add("Воздух на впуске", Tone::Text, "%d °C", c.A(0x0F) - 40);
    if (c.pid("Расход воздуха MAF", 0x10))
      c.add("Расход воздуха MAF", Tone::Text, "%.1f г/с", c.AB(0x10) / 100.0f);
    if (c.pid("Атм. давление", 0x33)) c.add("Атм. давление", Tone::Text, "%d кПа", c.A(0x33));
    if (c.pid("Наружный воздух", 0x46)) c.add("Наружный воздух", Tone::Text, "%d °C", c.A(0x46) - 40);
  }
  return s;
}

St nThrottle(Ctx& c) {
  const St s = c.fresh(0x11) ? St::Ok : St::NoData;
  if (c.out) {
    struct P { const char* k; uint8_t p; };
    static const P kList[] = {{"Дроссель", 0x11},      {"Дроссель относит.", 0x45}, {"Дроссель B", 0x47},
                              {"Педаль газа D", 0x49}, {"Педаль газа E", 0x4A},     {"Заданный дроссель", 0x4C}};
    for (const P& p : kList)
      if (c.pid(p.k, p.p)) c.add(p.k, Tone::Text, "%d %%", c.A(p.p) * 100 / 255);
  }
  return s;
}

St nFuel(Ctx& c) {
  if (!c.fresh(0x06) && !c.fresh(0x03)) {
    c.pid("Краткоср. коррекция", 0x06);
    c.pid("Долгоср. коррекция", 0x07);
    return St::NoData;
  }
  const float st = c.fresh(0x06) ? (c.A(0x06) - 128) * 100 / 128.0f : 0;
  const float lt = c.fresh(0x07) ? (c.A(0x07) - 128) * 100 / 128.0f : 0;
  const float sum = fabsf(st + lt);
  const bool fault = c.fresh(0x03) && (c.A(0x03) & (0x08 | 0x10));
  St s = fault || sum > 20 ? St::Bad : sum > 10 ? St::Warn : St::Ok;
  if (c.hasDtc(0x017)) s = St::Bad;  // P017x — смесь
  if (c.out) {
    if (c.pid("Режим", 0x03)) {
      const int f = c.A(0x03);
      c.add("Режим", fault ? Tone::Bad : Tone::Text, "%s",
            f & 1   ? "холодный, без лямбды"
            : f & 2 ? "по лямбде (норма)"
            : f & 4 ? "обогащение под нагрузкой"
            : f & 8 ? "без лямбды: ошибка"
            : f & 16 ? "лямбда: ошибка"
                     : "--");
    }
    if (c.pid("Краткоср. коррекция", 0x06)) c.add("Краткоср. коррекция", Tone::Text, "%+.1f %%", st);
    if (c.pid("Долгоср. коррекция", 0x07)) c.add("Долгоср. коррекция", stTone(s), "%+.1f %%", lt);
    c.add("Сумма коррекций", stTone(s), "%+.1f %%", st + lt);
    if (c.pid("Уровень топлива", 0x2F)) c.add("Уровень топлива", Tone::Text, "%d %%", c.A(0x2F) * 100 / 255);
  }
  return s;
}

St nIgnition(Ctx& c) {
  const bool mis = c.hasDtc(0x030);
  const St s = mis ? St::Bad : c.fresh(0x0E) ? St::Ok : St::NoData;
  if (c.out) {
    if (c.pid("Угол опережения", 0x0E)) c.add("Угол опережения", Tone::Text, "%.1f °", c.A(0x0E) / 2.0f - 64);
    c.add("Пропуски (P030x)", mis ? Tone::Bad : Tone::Ok, mis ? "есть" : "нет");
    if (c.monSupported(1, 0))
      c.add("Самотест пропусков", c.monDone(1, 4) ? Tone::Ok : Tone::Warn, c.monDone(1, 4) ? "готов" : "не готов");
  }
  return s;
}

St nLambda(Ctx& c) {
  const bool dtc = c.hasDtc(0x013) || c.hasDtc(0x014) || c.hasDtc(0x015) || c.hasDtc(0x016);
  const bool sup = c.monSupported(2, 5);
  const St s = dtc                             ? St::Bad
               : (sup && !c.monDone(3, 5))     ? St::Warn
               : (c.fresh(0x24) || c.fresh(0x34) || c.fresh(0x15)) ? St::Ok
                                                                    : St::NoData;
  if (c.out) {
    if (c.fresh(0x34)) c.add("Передняя (ШДК), λ", Tone::Text, "%.3f", c.AB(0x34) * 2.0f / 65536);
    else if (c.pid("Передняя (ШДК), λ", 0x24)) c.add("Передняя (ШДК), λ", Tone::Text, "%.3f", c.AB(0x24) * 2.0f / 65536);
    if (c.fresh(0x34)) c.add("Ток ШДК", Tone::Text, "%.2f мА", c.CD(0x34) / 256.0f - 128);
    if (c.pid("Задняя, напряжение", 0x15)) c.add("Задняя, напряжение", Tone::Text, "%.2f В", c.A(0x15) / 200.0f);
    if (c.pid("Заданная λ", 0x44)) c.add("Заданная λ", Tone::Text, "%.3f", c.AB(0x44) * 2.0f / 65536);
    if (sup) c.add("Самотест датчиков", c.monDone(3, 5) ? Tone::Ok : Tone::Warn, c.monDone(3, 5) ? "готов" : "не готов");
    if (c.monSupported(2, 6))
      c.add("Самотест подогрева", c.monDone(3, 6) ? Tone::Ok : Tone::Warn, c.monDone(3, 6) ? "готов" : "не готов");
    c.add("Ошибки P013x–P016x", dtc ? Tone::Bad : Tone::Ok, dtc ? "есть" : "нет");
  }
  return s;
}

St nCat(Ctx& c) {
  const bool dtc = c.hasDtc(0x042);
  const bool sup = c.monSupported(2, 0);
  const St s = dtc ? St::Bad : sup ? (c.monDone(3, 0) ? St::Ok : St::Warn) : St::NoData;
  if (c.out) {
    if (sup) c.add("Самотест", c.monDone(3, 0) ? Tone::Ok : Tone::Warn, c.monDone(3, 0) ? "готов" : "не готов");
    if (c.pid("Температура", 0x3C)) c.add("Температура", Tone::Text, "%d °C", c.AB(0x3C) / 10 - 40);
    c.add("Ошибки P042x", dtc ? Tone::Bad : Tone::Ok, dtc ? "есть" : "нет");
  }
  return s;
}

St nEvap(Ctx& c) {
  const bool dtc = c.hasDtc(0x044) || c.hasDtc(0x045);
  const bool sup = c.monSupported(2, 2);
  const St s = dtc ? St::Bad : sup ? (c.monDone(3, 2) ? St::Ok : St::Warn) : St::NoData;
  if (c.out) {
    if (sup) c.add("Самотест", c.monDone(3, 2) ? Tone::Ok : Tone::Warn, c.monDone(3, 2) ? "готов" : "не готов");
    c.add("Ошибки P044x–P045x", dtc ? Tone::Bad : Tone::Ok, dtc ? "есть" : "нет");
    c.add("Что это", Tone::Dim, "улавливание паров топлива");
  }
  return s;
}

St nPower(Ctx& c) {
  if (!c.fresh(0x42)) {
    c.pid("Напряжение", 0x42);
    return St::NoData;
  }
  const float v = c.AB(0x42) / 1000.0f;
  const bool running = c.fresh(0x0C) && c.AB(0x0C) / 4 > 400;
  St s = running ? (v < 13.0f || v > 15.0f ? St::Warn : St::Ok) : (v < 12.0f ? St::Bad : v < 12.4f ? St::Warn : St::Ok);
  if (running && (v < 12.5f || v > 15.5f)) s = St::Bad;
  c.add("Напряжение", stTone(s), "%.2f В", v);
  c.add("Двигатель", Tone::Text, running ? "работает" : "заглушен");
  c.add("Оценка", stTone(s), "%s",
        running ? (s == St::Ok ? "генератор заряжает" : "проверить заряд")
                : (s == St::Ok ? "АКБ заряжен" : "АКБ разряжен"));
  return s;
}

St nReady(Ctx& c) {
  if (!c.fresh(0x01)) {
    c.add("Данные", Tone::Dim, "--");
    return St::NoData;
  }
  struct M { const char* n; uint8_t sb, sbit, ib, ibit; };
  static const M k[] = {{"Пропуски зажигания", 1, 0, 1, 4}, {"Топливная система", 1, 1, 1, 5},
                        {"Компоненты", 1, 2, 1, 6},         {"Катализатор", 2, 0, 3, 0},
                        {"Подогрев катализ.", 2, 1, 3, 1},  {"EVAP", 2, 2, 3, 2},
                        {"Втор. воздух", 2, 3, 3, 3},       {"Лямбда-зонды", 2, 5, 3, 5},
                        {"Подогрев лямбд", 2, 6, 3, 6},     {"EGR", 2, 7, 3, 7}};
  int notReady = 0;
  for (const M& m : k) {
    if (!c.monSupported(m.sb, m.sbit)) continue;
    const bool ok = c.monDone(m.ib, m.ibit);
    if (!ok) notReady++;
    c.add(m.n, ok ? Tone::Ok : Tone::Warn, ok ? "готов" : "не готов");
  }
  return notReady ? St::Warn : St::Ok;
}

St nDtc(Ctx& c) {
  const obd::Ecu& en = c.d.engine;
  const obd::Ecu& tc = c.d.tcu;
  const int st = en.nStored + tc.nStored, pe = en.nPending + tc.nPending;
  const bool any = en.haveStored || tc.haveStored;
  if (c.out) {
    if (any) {
      c.add("Сохранённых", st ? Tone::Bad : Tone::Ok, "%d", st);
      c.add("Ожидающих", pe ? Tone::Warn : Tone::Ok, "%d", pe);
    } else {
      c.add("Сохранённых", Tone::Dim, "--");
      c.add("Ожидающих", Tone::Dim, "--");
    }
    char t[6];
    for (const obd::Ecu* e : {&en, &tc}) {
      const bool eng = e == &en;
      for (int i = 0; i < e->nStored; i++) {
        obd::dtcText(e->stored[i], t);
        c.add(eng ? "Двигатель" : "АКПП", Tone::Bad, "%s", t);
      }
      for (int i = 0; i < e->nPending; i++) {
        obd::dtcText(e->pending[i], t);
        c.add(eng ? "Двиг. (ожид.)" : "АКПП (ожид.)", Tone::Warn, "%s", t);
      }
    }
  }
  return !any ? St::NoData : st ? St::Bad : pe ? St::Warn : St::Ok;
}

St nCan(Ctx& c) {
  const Bus& b = c.in.bus;
  const St s = b.busError ? St::Bad : b.fps ? St::Ok : St::Warn;
  if (c.out) {
    c.add("Состояние", stTone(s), b.busError ? "ошибка шины" : b.fps ? "работает" : "тишина");
    c.add("Кадров в секунду", Tone::Text, "%lu", (unsigned long)b.fps);
    c.add("Режим P1", b.active ? Tone::Info : Tone::Text, "%s",
          b.active ? "запросы OBD" : b.requested ? "запросы остановлены" : "только чтение");
    if (b.busError) c.add("Запросы OBD", Tone::Bad, "выкл. из-за ошибок шины");
  }
  return s;
}

St nMotion(Ctx& c) {
  const St s = c.fresh(0x0D) || c.fresh(0x0C) ? St::Info : St::NoData;
  if (c.out) {
    if (c.pid("Скорость", 0x0D)) c.add("Скорость", Tone::Text, "%d км/ч", c.A(0x0D));
    if (c.pid("Обороты", 0x0C)) c.add("Обороты", Tone::Text, "%d об/мин", c.AB(0x0C) / 4);
    if (c.pid("Абс. нагрузка", 0x43)) c.add("Абс. нагрузка", Tone::Text, "%d %%", c.AB(0x43) * 100 / 255);
  }
  return s;
}

typedef St (*NodeFn)(Ctx&);
struct NodeDef {
  const char* name;
  NodeFn fn;
  Zone zone;
};

// Порядок — как на макете (2 столбца × 8 строк, по строкам)
const NodeDef kNodes[kNodeCount] = {
    {"Двигатель", nEngine, Zone::EngineBay}, {"Check Engine", nMil, Zone::EngineBay},
    {"АКПП", nTcu, Zone::Trans},             {"Ошибки", nDtc, Zone::None},
    {"Охлаждение", nCool, Zone::EngineBay},  {"Впуск", nIntake, Zone::EngineBay},
    {"Дроссель", nThrottle, Zone::EngineBay}, {"Топливо", nFuel, Zone::EngineBay},
    {"Зажигание", nIgnition, Zone::EngineBay}, {"Лямбда", nLambda, Zone::FrontUnder},
    {"Катализатор", nCat, Zone::FrontUnder}, {"EVAP", nEvap, Zone::Tank},
    {"Бортсеть", nPower, Zone::EngineBay},   {"Самотесты", nReady, Zone::None},
    {"Движение", nMotion, Zone::None},       {"CAN-шина", nCan, Zone::None},
};

}  // namespace

const char* nodeName(int node) { return node >= 0 && node < kNodeCount ? kNodes[node].name : ""; }

Zone zone(int node) { return node >= 0 && node < kNodeCount ? kNodes[node].zone : Zone::None; }

St status(int node, const Input& in, Detail* detail) {
  if (node < 0 || node >= kNodeCount) return St::NoData;
  if (detail) detail->n = 0;
  Ctx c{*in.d, in, detail};
  return kNodes[node].fn(c);
}

const char* stText(St s) {
  switch (s) {
    case St::Ok: return "НОРМА";
    case St::Info: return "ИНФО";
    case St::Warn: return "ВНИМАНИЕ";
    case St::Bad: return "НЕИСПРАВНОСТЬ";
    default: return "НЕТ ДАННЫХ";
  }
}

}  // namespace sys
