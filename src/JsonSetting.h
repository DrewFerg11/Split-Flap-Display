#pragma once

#include <Preferences.h>
#include <vector>

typedef enum {
    JST_STR,
    JST_INT,
    JST_FLOAT,
    JST_INT_VECTOR
} JsonSettingType;

class JsonSetting {
  public:
    JsonSetting(String strDefault) : type(JsonSettingType::JST_STR), strDefault(strDefault) {}
    JsonSetting(int intDefault) : type(JsonSettingType::JST_INT), intDefault(intDefault) {}
    JsonSetting(float floatDefault) : type(JsonSettingType::JST_FLOAT), floatDefault(floatDefault) {
        strDefault = String(floatDefault);
    }
    JsonSetting(std::vector<int> intVectorDefault)
        : type(JsonSettingType::JST_INT_VECTOR), intVectorDefault(intVectorDefault) {
        strDefault = intVectorToString(intVectorDefault);
    }

    // Limits for a number. A save with a value outside them is refused.
    JsonSetting &between(float min, float max) {
        hasRange = true;
        rangeMin = min;
        rangeMax = max;
        return *this;
    }
    // For whole numbers a range can't describe. `allowed` finishes "<key> must be ...".
    JsonSetting &check(bool (*accepts)(int), const char *allowed) {
        this->accepts = accepts;
        allowedText = allowed;
        return *this;
    }

    bool validate(String str);
    String getLastValidationError() { return lastValidationError; }

    // The number in `str`, written the way JSON writes one. False for anything else: an empty
    // box on the settings page, text, or a number too large to hold.
    static bool parseNumber(const String &str, double &value);

  private:
    JsonSettingType type;

    String strDefault;
    int intDefault;
    float floatDefault;
    std::vector<int> intVectorDefault;

    String intVectorToString(const std::vector<int> &vec);

    bool hasRange = false;
    float rangeMin = 0;
    float rangeMax = 0;
    bool (*accepts)(int) = nullptr;
    const char *allowedText = "";

    String lastValidationError;
    bool validateIntVector(String str);
    bool validateNumber(const String &str);

    friend class JsonSettings;
};
