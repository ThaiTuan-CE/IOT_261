#ifndef ESPNOW_CONTROL_H
#define ESPNOW_CONTROL_H

enum class FanCommand {
    Auto = 1,
    On = 2,
    Off = 3
};

void espnow_control_loop();

void requestFanControl(FanCommand command);

void getFanStatus(
    bool &automatic,
    bool &requested,
    int &relay
);

#endif
