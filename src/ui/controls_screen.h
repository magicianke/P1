#pragma once
#include "../input/buttons.h"

// Рабочий стол «Настройки»: сетка плиток 3×3 — яркость P1, яркость / громкость / трек / звук Teyes,
// обновление по Wi-Fi, запросы OBD (вкл/выкл, по умолчанию выкл, сохраняется в NVS).
// Джойстик — выбор плитки по сетке, энкодер — изменить значение, OK — для плиток-кнопок («ЗВУК»).
// Яркость P1 — подсветка этого экрана (сохраняется в NVS), Teyes — команды пульту по ESP-NOW,
// пульт исполняет их на магнитоле по USB HID.
namespace ui {

// Загрузить яркость и флаг запросов OBD из NVS и применить (после displayBegin() и canbus::begin()).
void controlsBegin();
void controlsEnter();
void controlsLoop(input::Event ev);
// Звать из loop() на любом экране: отложенное сохранение яркости в NVS.
void controlsService();
// Вернуть подсветку на значение из настроек (после заставки и стирания).
void controlsApplyBrightness();

}  // namespace ui
