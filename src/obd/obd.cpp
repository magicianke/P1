#include "obd.h"

#include <stdio.h>
#include <initializer_list>
#include <string.h>

namespace obd {

namespace {

// Коды из ответа 0x43 / 0x47: p[0] — сервис, p[1] — число кодов (у CAN), дальше по 2 байта
void parseDtc(const uint8_t* p, int len, uint16_t* list, uint8_t& n) {
  int cnt = p[1];
  const uint8_t* d = p + 2;
  if (2 + cnt * 2 > len) {  // ответ без счётчика (старый формат)
    cnt = (len - 1) / 2;
    d = p + 1;
  }
  n = 0;
  for (int i = 0; i < cnt && n < kMaxDtc; i++) {
    uint16_t c = (uint16_t)(d[i * 2] << 8 | d[i * 2 + 1]);
    if (c) list[n++] = c;
  }
}

void handlePayload(Data& data, uint32_t rx, const uint8_t* p, int len, uint32_t now) {
  Ecu* e = rx == 0x7E8 ? &data.engine : rx == 0x7E9 ? &data.tcu : nullptr;
  if (!e || len < 1) return;
  e->seen = true;
  e->ms = now;
  if (p[0] == 0x41 && len >= 2 && rx == 0x7E8) {
    const uint8_t n = p[1];
    if (n == 0x00 || n == 0x20 || n == 0x40) {  // битовая карта поддерживаемых PID
      if (len >= 6) {
        const uint32_t bits = (uint32_t)p[2] << 24 | (uint32_t)p[3] << 16 | (uint32_t)p[4] << 8 | p[5];
        for (int i = 0; i < 32; i++)
          if (n + 1 + i < kPidCount) data.supported[n + 1 + i] = bits & (1u << (31 - i));
        data.haveMap[n / 0x20] = true;
      }
    } else if (n < kPidCount) {
      Pid& d = data.pid[n];
      d.len = (uint8_t)(len - 2 < 4 ? len - 2 : 4);
      memcpy(d.v, p + 2, d.len);
      d.ms = now ? now : 1;
    }
  } else if (p[0] == 0x43 && len >= 2) {
    parseDtc(p, len, e->stored, e->nStored);
    e->haveStored = true;
  } else if (p[0] == 0x47 && len >= 2) {
    parseDtc(p, len, e->pending, e->nPending);
    e->havePending = true;
  }
}

IsoTp& tpFor(Rx& rx, uint32_t id) {
  for (IsoTp& t : rx.tp)
    if (t.rx == id) return t;
  for (IsoTp& t : rx.tp)
    if (!t.rx) {
      t.rx = (uint16_t)id;
      return t;
    }
  return rx.tp[0];
}

// Нужные PID сервиса 01 (из них опрашиваются только поддерживаемые)
constexpr uint8_t kWanted[] = {0x01, 0x03, 0x04, 0x05, 0x06, 0x07, 0x0C, 0x0D, 0x0E, 0x0F, 0x10,
                               0x11, 0x15, 0x1F, 0x21, 0x24, 0x2F, 0x30, 0x31, 0x33, 0x34, 0x3C,
                               0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x49, 0x4A, 0x4C, 0x4D, 0x4E};
constexpr int kWantedN = sizeof(kWanted);

void request(uint8_t out[8], uint8_t mode, int pid) {
  memset(out, 0, 8);
  if (pid >= 0) {
    out[0] = 2;
    out[1] = mode;
    out[2] = (uint8_t)pid;
  } else {
    out[0] = 1;
    out[1] = mode;
  }
}

}  // namespace

bool onFrame(Data& d, Rx& rx, uint32_t id, const uint8_t* data, uint8_t dlc, uint32_t now, uint32_t* fcId,
             uint8_t fc[8]) {
  if (id < kRxFirst || id > kRxLast || dlc < 2) return false;
  const uint8_t pci = data[0] >> 4;
  IsoTp& t = tpFor(rx, id);
  if (pci == 0) {  // одиночный кадр
    const int len = data[0] & 0x0F;
    if (len >= 1 && len <= 7 && len < dlc) handlePayload(d, id, data + 1, len, now);
    return false;
  }
  if (pci == 1) {  // первый кадр: ответить Flow Control «шли всё, без пауз»
    if (dlc < 8) return false;
    int need = (data[0] & 0x0F) << 8 | data[1];
    t.need = need < (int)sizeof(t.buf) ? need : (int)sizeof(t.buf);
    t.have = 6;
    memcpy(t.buf, data + 2, 6);
    t.seq = 1;
    *fcId = id - 8;
    memset(fc, 0, 8);
    fc[0] = 0x30;
    return txAllowed(*fcId);
  }
  if (pci == 2 && t.need) {  // последующий кадр
    if ((data[0] & 0x0F) != (t.seq & 0x0F)) {
      t.need = 0;
      return false;
    }
    int n = t.need - t.have;
    if (n > 7) n = 7;
    if (n > dlc - 1) n = dlc - 1;
    memcpy(t.buf + t.have, data + 1, n);
    t.have += n;
    t.seq++;
    if (t.have >= t.need) {
      handlePayload(d, id, t.buf, t.need, now);
      t.need = 0;
    }
  }
  return false;
}

bool nextRequest(Poller& p, const Data& d, uint32_t now, uint8_t out[8]) {
  if ((int32_t)(now - p.nextMs) < 0) return false;
  p.nextMs = now + kReqGapMs;
  for (int guard = 0; guard < kWantedN + 6; guard++) {
    if (p.idx < 0) {  // карты PID 00 / 20 / 40
      const int m = p.idx + 3;
      p.idx++;
      if (!d.haveMap[m] && (m == 0 || d.supported[m * 0x20])) {
        request(out, 0x01, m * 0x20);
        return true;
      }
      continue;
    }
    if (p.idx < kWantedN) {
      const uint8_t pid = kWanted[p.idx++];
      if (!d.haveMap[0] || !d.unsupported(pid)) {  // карты нет — пробуем всё
        request(out, 0x01, pid);
        return true;
      }
      continue;
    }
    if (p.idx == kWantedN) {
      p.idx++;
      request(out, 0x03, -1);  // сохранённые ошибки
      return true;
    }
    p.idx = -3;
    request(out, 0x07, -1);  // ожидающие ошибки
    return true;
  }
  return false;
}

void dtcText(uint16_t c, char out[6]) {
  static const char k[] = {'P', 'C', 'B', 'U'};
  snprintf(out, 6, "%c%X%X%X%X", k[c >> 14], (c >> 12) & 3, (c >> 8) & 0xF, (c >> 4) & 0xF, c & 0xF);
}

bool hasDtc(const Data& d, uint16_t prefix3, bool pendingToo) {
  for (const Ecu* e : {&d.engine, &d.tcu}) {
    for (int i = 0; i < e->nStored; i++)
      if ((e->stored[i] >> 4) == prefix3) return true;
    if (pendingToo)
      for (int i = 0; i < e->nPending; i++)
        if ((e->pending[i] >> 4) == prefix3) return true;
  }
  return false;
}

size_t allDtc(const Data& d, uint16_t* out, size_t max) {
  size_t n = 0;
  auto add = [&](uint16_t c) {
    for (size_t i = 0; i < n; i++)
      if (out[i] == c) return;
    if (n < max) out[n++] = c;
  };
  for (const Ecu* e : {&d.engine, &d.tcu}) {
    for (int i = 0; i < e->nStored; i++) add(e->stored[i]);
    for (int i = 0; i < e->nPending; i++) add(e->pending[i]);
  }
  return n;
}

void fillDemo(Data& d, uint32_t now, int step) {
  memset(&d, 0, sizeof(d));
  if (!now) now = 1;
  for (int m = 0; m < 3; m++) d.haveMap[m] = true;
  auto put = [&](uint8_t p, uint8_t a, uint8_t b = 0, uint8_t c = 0, uint8_t e = 0) {
    d.supported[p] = true;
    d.pid[p] = {{a, b, c, e}, 4, now};
  };
  // Мониторы готовности: пропуски, топливо, компоненты, катализатор, EVAP, лямбды, подогрев
  put(0x01, step >= 1 ? 0x81 : 0x00, 0x07, 0x65, step >= 1 ? 0x01 : 0x00);
  put(0x03, 0x02);                     // по лямбде
  put(0x04, 0x40);                     // нагрузка 25 %
  put(0x05, 89 + 40);                  // ОЖ 89 °C
  put(0x06, 132);                      // +3,1 %
  put(0x07, 140);                      // +9,4 %
  put(0x0C, (2350 * 4) >> 8, (2350 * 4) & 0xFF);
  put(0x0D, 64);
  put(0x0E, 128 + 24);                 // +12°
  put(0x0F, 25 + 40);
  put(0x10, 0x03, 0x20);               // 8 г/с
  put(0x11, 40);
  put(0x15, 140, 0xFF);                // задняя лямбда 0,7 В
  put(0x1F, 0x04, 0xB0);               // 1200 с
  put(0x21, 0, step >= 1 ? 12 : 0);
  put(0x24, 0x80, 0x00, 0x80, 0x00);   // λ = 1,0
  put(0x2F, 0);
  d.supported[0x2F] = false;           // уровень топлива — «не поддерж.»
  d.pid[0x2F].ms = 0;
  put(0x30, 40);
  put(0x31, 0x02, 0x10);
  put(0x33, 99);
  put(0x3C, 0x1D, 0x4C);               // катализатор 710 °C
  put(0x42, 0x31, 0x38);               // 12,6 В
  put(0x46, 12 + 40);
  d.engine = {};
  d.engine.seen = true;
  d.engine.ms = now;
  d.engine.haveStored = d.engine.havePending = true;
  if (step >= 1) d.engine.stored[d.engine.nStored++] = 0x0420;
  if (step >= 2) d.engine.pending[d.engine.nPending++] = 0x0301;
}

}  // namespace obd
