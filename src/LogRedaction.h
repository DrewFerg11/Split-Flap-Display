#pragma once

#include <ArduinoJson.h>

static const char *const SECRET_KEYS[] = {"password", "mqtt_pass", "otaPass", "adminPass"};

// Only log a redacted copy of settings; never modify the request being saved.
inline void redactSecrets(JsonDocument &document) {
    for (const char *key : SECRET_KEYS) {
        if (document.as<JsonObject>().containsKey(key)) {
            document[key] = "***";
        }
    }
}

// For answers to the web page, which nobody has to log in for: leaves the passwords out and
// lists the names of those that are set.
inline void hideSecrets(JsonDocument &document) {
    JsonArray saved = document["savedPasswords"].to<JsonArray>();
    for (const char *key : SECRET_KEYS) {
        if (document[key].as<String>() != "" && ! document[key].isNull()) saved.add(key);
        document.remove(key);
    }
}
