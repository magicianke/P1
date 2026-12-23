#pragma once
#include <stddef.h>
#include <stdint.h>

// OBD-II поверх CAN: разбор ответов (ISO-TP), расписание запросов, коды ошибок.
// Чистые функции без зависимостей от железа (собираются и на ПК). Передачу в шину делает
// can/twai_bus.cpp — только при включённых запросах (экран «Настройки», плитка «OBD»)
// и только на 0x7DF / 0x7E0–0x7E7 (CLAUDE.md, правила 2 и 3). Сервис 04 (сброс ошибок) не шлём.
//
// Логика перенесена из sketches/P1_systems/P1_systems.ino.
namespace obd {

constexpr uint32_t kFunctionalId = 0x7DF;  // запрос всем блокам
constexpr uint32_t kRxFirst = 0x7E8;       // ответы 0x7E8..0x7EF
constexpr uint32_t kRxLast = 0x7EF;
constexpr uint32_t kStaleMs = 15000;  // ответ старше — значение «--»
constexpr uint32_t kReqGapMs = 150;   // пауза между запросами: ~6,7/с, остаток бюджета — на Flow Control
constexpr int kPidCount = 0x60;
constexpr int kMaxDtc = 12;

// Передача в шину разрешена только на эти ID
constexpr bool txAllowed(uint32_t id) { return id == kFunctionalId || (id >= 0x7E0 && id <= 0x7E7); }

struct Pid {
  uint8_t v[4];
  uint8_t len;
  uint32_t ms;  // 0 — ответа не было
};

struct Ecu {
  bool seen;
  uint32_t ms;  // последний ответ блока
  uint16_t stored[kMaxDtc];
  uint8_t nStored;
  bool haveStored;  // был ответ на сервис 03
  uint16_t pending[kMaxDtc];
  uint8_t nPending;
  bool havePending;  // был ответ на сервис 07
};

struct Data {
  Pid pid[kPidCount];            // ответы двигателя (0x7E8) на сервис 01
  bool supported[kPidCount];     // из битовых карт PID 00/20/40
  bool haveMap[3];
  Ecu engine;  // 0x7E8
  Ecu tcu;     // 0x7E9

  bool fresh(uint8_t p, uint32_t now) const { return pid[p].ms && now - pid[p].ms < kStaleMs; }
  // «Не поддерживается» — только если карта PID получена и бит снят
  // PID 01..20 — в карте 00, 21..40 — в карте 20, 41..5F — в карте 40
  bool unsupported(uint8_t p) const {
    const int m = p ? (p - 1) / 0x20 : 0;
    return haveMap[m > 2 ? 2 : m] && !supported[p];
  }
  int A(uint8_t p) const { return pid[p].v[0]; }
  int B(uint8_t p) const { return pid[p].v[1]; }
  int AB(uint8_t p) const { return (pid[p].v[0] << 8) | pid[p].v[1]; }
  int CD(uint8_t p) const { return (pid[p].v[2] << 8) | pid[p].v[3]; }
  static bool alive(const Ecu& e, uint32_t now) { return e.seen && now - e.ms < kStaleMs; }
};

// Сборка многокадровых ответов (ISO 15765-2), по одной на ID ответа
struct IsoTp {
  uint16_t rx;
  uint8_t buf[64];
  int need, have;
  uint8_t seq;
};
struct Rx {
  IsoTp tp[8];
};

// Разбор кадра с ID 0x7E8..0x7EF. true — нужен Flow Control: 8 байт fc на ID *fcId
// (это 0x7E0..0x7E7, ID запроса того же блока).
bool onFrame(Data& d, Rx& rx, uint32_t id, const uint8_t* data, uint8_t dlc, uint32_t now, uint32_t* fcId,
             uint8_t fc[8]);

// Расписание опроса: карты PID 00/20/40, затем по кругу нужные поддерживаемые PID, затем 03 и 07.
struct Poller {
  int idx = -3;
  uint32_t nextMs = 0;
};
// true — пора слать запрос: 8 байт в out, ID — kFunctionalId.
bool nextRequest(Poller& p, const Data& d, uint32_t now, uint8_t out[8]);

// Код ошибки → «P0420»
void dtcText(uint16_t code, char out[6]);

// Есть ли код P0xyz с первыми тремя цифрами prefix3 (0x030 → P030x)
bool hasDtc(const Data& d, uint16_t prefix3, bool pendingToo);

// Все коды (сохранённые и ожидающие, двигатель и АКПП) без повторов. Возвращает число.
size_t allDtc(const Data& d, uint16_t* out, size_t max);

// Демо-данные для проверки экранов без машины (Serial: «demo obd»). step: 0 — норма,
// 1 — P0420 (катализатор), 2 — ещё и P0301 (пропуски, критичная).
void fillDemo(Data& d, uint32_t now, int step);

}  // namespace obd
