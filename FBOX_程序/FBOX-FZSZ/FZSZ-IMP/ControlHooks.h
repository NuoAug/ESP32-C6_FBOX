#pragma once
#include <stdint.h>
// These hooks run on Arduino's loop task; BLE callbacks only enqueue bytes/events.
void controlInit();
void controlPoll();
void controlImu(bool valid, float dt);
void controlOverlay();
bool controlConnected();
bool controlDebugActive();
bool controlPairing();
uint16_t controlCo2();
int controlWeatherIcon();
const char* controlWeatherName();
void controlTile(uint16_t* pixels, int width, int height, int x, int y);
