#pragma once

#include <Arduino.h>

// GPIOs an I2C bus can use on this chip: they exist, can drive a line, and don't go to the
// flash memory. Saving one that goes to the flash stops the board from starting.
inline bool isUsablePin(int pin) {
#if defined(CONFIG_IDF_TARGET_ESP32C3)
    // 11-17: flash and its supply
    return (pin >= 0 && pin <= 10) || (pin >= 18 && pin <= 21);
#elif defined(CONFIG_IDF_TARGET_ESP32S3)
    // 22-25 don't exist, 26-32: flash and PSRAM
    return (pin >= 0 && pin <= 21) || (pin >= 33 && pin <= 48);
#else
    // ESP32. 6-11: flash, 34-39: input only, the rest of the gaps don't exist
    return (pin >= 0 && pin <= 5) || (pin >= 12 && pin <= 19) || (pin >= 21 && pin <= 23) || (pin >= 25 && pin <= 27) ||
        pin == 32 || pin == 33;
#endif
}
