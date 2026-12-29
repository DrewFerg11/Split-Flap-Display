#pragma once

#include <Arduino.h>

#define MAX_CHARSET 48

// Measured geometry of one physical module. Motors, magnets and printed drums all
// differ slightly, so the shared stepsPerRot / evenly spaced flaps are only a starting
// point. Kept apart from JsonSettings so a settings reset or edit can't lose it.
struct ModuleCalibration
{
    bool enabled = true;                  // false: never drive this module's motor (e.g. it is broken)
    int stepsPerRot = 0;                  // 0: use the shared stepsPerRot setting
    int numChars = 0;                     // 0: flaps are evenly spaced; otherwise must match the charset
    int16_t flapSteps[MAX_CHARSET] = {0}; // steps past the magnet edge at which to stop for each character
};

bool loadModuleCalibration(int moduleIndex, ModuleCalibration &out); // false if none is stored
bool saveModuleCalibration(int moduleIndex, const ModuleCalibration &calibration);

// nullptr when usable, otherwise why not
const char *validateModuleCalibration(const ModuleCalibration &calibration);
