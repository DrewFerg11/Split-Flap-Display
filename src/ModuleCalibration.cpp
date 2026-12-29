#include "ModuleCalibration.h"

#include <Preferences.h>

// Stored as text ("version;enabled;stepsPerRot;s0,s1,...") rather than a raw struct, so
// it survives compiler and layout changes and can be read back while debugging.
static const char *const CALIBRATION_NAMESPACE = "calibration";
static const int CALIBRATION_VERSION = 1;

static String keyFor(int moduleIndex) {
    return String("m") + String(moduleIndex);
}

const char *validateModuleCalibration(const ModuleCalibration &c) {
    if (c.stepsPerRot != 0 && (c.stepsPerRot < 1000 || c.stepsPerRot > 5000)) return "stepsPerRot out of range";
    if (c.numChars < 0 || c.numChars > MAX_CHARSET) return "too many flap positions";
    if (c.numChars != 0 && c.stepsPerRot == 0) return "flap positions need stepsPerRot";
    for (int i = 0; i < c.numChars; i++) {
        if (c.flapSteps[i] < 0 || c.flapSteps[i] >= c.stepsPerRot) return "flap position outside one rotation";
    }
    return nullptr;
}

bool loadModuleCalibration(int moduleIndex, ModuleCalibration &out) {
    Preferences preferences;
    String key = keyFor(moduleIndex);
    String text = "";
    // Read-write: opening a namespace that doesn't exist yet read-only logs an error
    if (preferences.begin(CALIBRATION_NAMESPACE, false)) {
        if (preferences.isKey(key.c_str())) text = preferences.getString(key.c_str(), "");
        preferences.end();
    }

    int version = 0, enabled = 1, stepsPerRot = 0, used = 0;
    if (sscanf(text.c_str(), "%d;%d;%d;%n", &version, &enabled, &stepsPerRot, &used) != 3 || used == 0 ||
        version != CALIBRATION_VERSION) {
        return false;
    }

    ModuleCalibration parsed;
    parsed.enabled = enabled != 0;
    parsed.stepsPerRot = stepsPerRot;
    const char *cursor = text.c_str() + used;
    while (*cursor != '\0' && parsed.numChars < MAX_CHARSET) {
        char *end = nullptr;
        long value = strtol(cursor, &end, 10);
        if (end == cursor) return false;
        parsed.flapSteps[parsed.numChars++] = (int16_t) value;
        cursor = (*end == ',') ? end + 1 : end;
    }
    if (validateModuleCalibration(parsed) != nullptr) return false;
    out = parsed;
    return true;
}

bool saveModuleCalibration(int moduleIndex, const ModuleCalibration &c) {
    if (validateModuleCalibration(c) != nullptr) return false;
    String text = String(CALIBRATION_VERSION) + ";" + String(c.enabled ? 1 : 0) + ";" + String(c.stepsPerRot) + ";";
    for (int i = 0; i < c.numChars; i++) {
        if (i > 0) text += ",";
        text += String((int) c.flapSteps[i]);
    }
    Preferences preferences;
    if (! preferences.begin(CALIBRATION_NAMESPACE, false)) return false;
    bool ok = preferences.putString(keyFor(moduleIndex).c_str(), text) > 0;
    preferences.end();
    return ok;
}
