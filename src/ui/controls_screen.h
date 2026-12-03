#pragma once
#include "../input/buttons.h"

// Рабочий стол «Настройки»: сетка плиток 3×2 — яркость P1, яркость / громкость / трек / звук Teyes.
// Джойстик — выбор плитки по сетке, энкодер — изменить значение, OK — для плиток-кнопок («ЗВУК»).
// Яркость P1 — подсветка этого экрана (сохраняется в NVS), Teyes — команды пульту по ESP-NOW,
// пульт исполняет их на магнитоле по USB HID.
namespace ui {

// Загрузить яркость из NVS и применить к подсветке (после displayBegin()).
void controlsBegin();
void controlsEnter();
void controlsLoop(input::Event ev);
// Звать из loop() на любом экране: отложенное сохранение яркости в NVS.
void controlsService();

}  // namespace ui
