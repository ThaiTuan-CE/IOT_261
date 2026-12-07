#ifndef IOT_LED_CONTROL_H
#define IOT_LED_CONTROL_H
#include <Arduino.h>
// Thread-safe access to physical LED outputs (1 = GPIO, 2 = NeoPixel).
bool setLedState(uint8_t led, bool on);
bool getLedStates(bool &led1, bool &led2);
#endif
