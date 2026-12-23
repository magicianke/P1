#pragma once
#include <stdint.h>

#include "obd.h"

// Узлы машины для экрана «Системы»: 16 узлов, статус каждого и подробные строки.
// Логика — из sketches/P1_systems/P1_systems.ino. Чистые функции, без железа.
namespace sys {

enum class St : uint8_t { NoData, Ok, Info, Warn, Bad };
// Цвет значения в подробных строках
enum class Tone : uint8_t { Text, Dim, Ok, Info, Warn, Bad };

struct Line {
  char k[48];  // UTF-8: кириллица — 2 байта на букву
  char v[40];
  Tone t;
};

constexpr int kMaxLines = 10;
struct Detail {
  Line lines[kMaxLines];
  int n;
};

// Состояние шины и опроса — для узла «CAN-шина»
struct Bus {
  uint32_t fps;
  bool busError;   // запросы выключены из-за ошибок шины
  bool requested;  // запросы OBD включены в настройках
  bool active;     // драйвер сейчас в активном режиме
};

struct Input {
  const obd::Data* d;
  Bus bus;
  uint32_t now;
};

enum Node : uint8_t {
  kEngine, kMil, kTcu, kDtc, kCool, kIntake, kThrottle, kFuel,
  kIgnition, kLambda, kCat, kEvap, kPower, kReady, kMotion, kCan,
  kNodeCount
};

const char* nodeName(int node);

// Статус узла; detail != nullptr — заполнить строки «параметр — значение» (до kMaxLines)
St status(int node, const Input& in, Detail* detail);

// Где узел на виде сбоку — для красного пятна на экране «Системы»
enum class Zone : uint8_t { None, EngineBay, FrontUnder, Tank, Trans };
Zone zone(int node);

const char* stText(St s);  // «НОРМА», «ВНИМАНИЕ», ...
inline Tone stTone(St s) {
  switch (s) {
    case St::Ok: return Tone::Ok;
    case St::Info: return Tone::Info;
    case St::Warn: return Tone::Warn;
    case St::Bad: return Tone::Bad;
    default: return Tone::Dim;
  }
}

}  // namespace sys
