#include "JsonSetting.h"

#include <climits>
#include <cmath>
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <string>

String JsonSetting::intVectorToString(const std::vector<int> &vec) {
    String result;
    for (size_t i = 0; i < vec.size(); ++i) {
        result += String(vec[i]);
        if (i < vec.size() - 1) {
            result += ",";
        }
    }
    return result;
}

bool JsonSetting::validate(String str) {
    switch (type) {
        case JsonSettingType::JST_INT_VECTOR: return validateIntVector(str);
        case JsonSettingType::JST_INT:
        case JsonSettingType::JST_FLOAT: return validateNumber(str);
        default: return true;
    }
}

bool JsonSetting::parseNumber(const String &str, double &value) {
    if (str.length() == 0) return false;
    for (size_t i = 0; i < str.length(); i++) {
        if (! isdigit((unsigned char) str[i]) && strchr("+-.eE", str[i]) == nullptr) return false;
    }
    char *end = nullptr;
    value = strtod(str.c_str(), &end);
    return end != str.c_str() && *end == '\0' && std::isfinite(value);
}

static String rangeLimit(float limit) {
    return limit == std::floor(limit) ? String((int) limit) : String(limit);
}

// The settings page sends numbers as text, and an emptied box as "". Stored unchecked, that
// became 0: a division by zero at the next start for stepsPerRot, a move that never ends for
// maxVel.
bool JsonSetting::validateNumber(const String &str) {
    double value = 0;
    bool isNumber = parseNumber(str, value);
    if (type == JsonSettingType::JST_INT) {
        isNumber = isNumber && value == std::floor(value) && std::fabs(value) <= INT_MAX;
    }
    if (! isNumber) {
        lastValidationError = type == JsonSettingType::JST_INT ? "must be a whole number" : "must be a number";
        return false;
    }
    if (hasRange && (value < rangeMin || value > rangeMax)) {
        lastValidationError = "must be between " + rangeLimit(rangeMin) + " and " + rangeLimit(rangeMax);
        return false;
    }
    if (accepts && ! accepts((int) value)) {
        lastValidationError = "must be " + String(allowedText);
        return false;
    }
    return true;
}

// Accept exactly what getIntVector() can parse back, so a saved value can never make
// std::stoi throw on the next boot: each comma-separated token is an optional '-' then
// digits, and fits in an int.
bool JsonSetting::validateIntVector(String str) {
    std::istringstream stream(str.c_str());
    std::string token;
    while (std::getline(stream, token, ',')) {
        size_t digits = token.size() > 0 && token[0] == '-' ? 1 : 0;
        if (digits == token.size() || token.find_first_not_of("0123456789", digits) != std::string::npos) {
            lastValidationError = "Non-integer value found";
            return false;
        }
        try {
            std::stoi(token);
        } catch (const std::out_of_range &) {
            lastValidationError = "Integer value out of range";
            return false;
        }
    }
    return true;
}
