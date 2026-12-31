#include "SplitFlapWebServer.h"

#include "BackgroundTick.h"
#include "LogRedaction.h"

#include <ArduinoJson.h>
#include <AsyncJson.h>
#include <algorithm>

#define AP_SSID "Split Flap Display"

#ifndef WIFI_SSID
#define WIFI_SSID ""
#endif

#ifndef WIFI_PASS
#define WIFI_PASS ""
#endif

SplitFlapWebServer::SplitFlapWebServer(JsonSettings &settings)
    : settings(settings), server(80), multiWordDelay(1000), rebootRequired(false), attemptReconnect(false),
      multiWordCurrentIndex(0), numMultiWords(0), wifiCheckInterval(1000), connectionMode(0), checkDateInterval(250),
      centering(1), accuracyCharIndex(0), accuracyDelay(5000), accuracyStepSize(1), lastAccuracyStepTime(0) {
    lastSwitchMultiTime = millis();
}

void SplitFlapWebServer::init() {
    if (! LittleFS.begin()) {
        Serial.println("An Error has occurred while mounting LittleFS");
    }

    // Also without the filesystem: it then uses UTC, and still starts the time sync
    setTimezone();
}

void SplitFlapWebServer::setTimezone() {
    const char *sntpServer = "pool.ntp.org";
    const char *defaultTz = "UTC0";
    String timezoneSetting = settings.getString("timezone");
    String posixTimezone = defaultTz;

    File file = LittleFS.open("/timezones.json", "r");
    if (! file) {
        Serial.println("Failed to open timezones.json; defaulting to UTC");
        configTzTime(defaultTz, sntpServer);
        return;
    }

    size_t size = file.size();
    std::unique_ptr<char[]> buffer(new char[size]);
    file.readBytes(buffer.get(), size);
    file.close();

    JsonDocument timezones;
    DeserializationError error = deserializeJson(timezones, buffer.get());

    if (error) {
        Serial.println("Failed to parse timezones.json: " + String(error.c_str()));
        configTzTime(defaultTz, sntpServer);
        return;
    }

    for (JsonPair kv : timezones.as<JsonObject>()) {
        String keyStr = kv.key().c_str();
        String valueStr = kv.value().as<String>();

        if (keyStr == timezoneSetting) {
            posixTimezone = valueStr;
            break;
        }
    }

    Serial.println("POSIX Timezone set to: " + posixTimezone);
    configTzTime(posixTimezone.c_str(), sntpServer);
}

// Totally didn't use AI to make these functions
//  Function to get current minute as a string
String SplitFlapWebServer::getCurrentMinute() {
    struct tm timeinfo;
    if (! getLocalTime(&timeinfo)) {
        return "";
    }
    char minuteStr[3];                           // Max "59" + null terminator
    sprintf(minuteStr, "%02d", timeinfo.tm_min); // Format as two-digit string
    return String(minuteStr);
}

// Function to get current hour as a string
String SplitFlapWebServer::getCurrentHour() {
    struct tm timeinfo;
    if (! getLocalTime(&timeinfo)) {
        return "";
    }
    char hourStr[3];                            // Max "59" + null terminator
    sprintf(hourStr, "%02d", timeinfo.tm_hour); // Format as two-digit string
    return String(hourStr);
}

// Function to get the first n characters of the day
String SplitFlapWebServer::getDayPrefix(int n) {
    struct tm timeinfo;
    if (! getLocalTime(&timeinfo)) {
        return "Err"; // Return error if time not available
    }

    // Get full weekday name
    char fullDay[10]; // Buffer for full day name
    strftime(fullDay, sizeof(fullDay), "%A", &timeinfo);

    // Extract first n characters
    char dayPrefix[n + 1];
    strncpy(dayPrefix, fullDay, n);
    dayPrefix[n] = '\0'; // Null-terminate the string

    return String(dayPrefix);
}

// Function to get the first n characters of the month
String SplitFlapWebServer::getMonthPrefix(int n) {
    struct tm timeinfo;
    if (! getLocalTime(&timeinfo)) {
        return "Err"; // Return error if time not available
    }

    // Get full month name
    char fullMonth[10]; // Buffer for full month name
    strftime(fullMonth, sizeof(fullMonth), "%B", &timeinfo);

    // Extract first n characters
    char monthPrefix[n + 1];
    strncpy(monthPrefix, fullMonth, n);
    monthPrefix[n] = '\0'; // Null-terminate the string

    return String(monthPrefix);
}

String SplitFlapWebServer::getCurrentDay() {
    struct tm timeinfo;
    if (! getLocalTime(&timeinfo)) {
        return "Err";                          // Return error if time is not available
    }

    char dayStr[3];                            // Buffer for the day number (max "31" + null terminator)
    sprintf(dayStr, "%02d", timeinfo.tm_mday); // Format as two-digit string

    return String(dayStr);
}

void SplitFlapWebServer::setMode(int targetMode) {
    settings.putInt("mode", targetMode);
}

int SplitFlapWebServer::getMode() {
    return settings.getInt("mode");
}

static const unsigned long WIFI_RETRY_MS = 5000;
static const unsigned long HOTSPOT_RETRY_MS = 30000;
static const unsigned long WIFI_ADDRESS_MS = 30000; // longer than connectToWifi() waits

void SplitFlapWebServer::checkWiFi() {
    if (connectionMode == 1) {
        if (WiFi.status() != WL_CONNECTED) retryWifi(WIFI_RETRY_MS);
    } else if (wifiConfigured && WiFi.softAPgetStationNum() == 0) {
        // On the hotspot only because the network wasn't there, e.g. a router still starting up.
        // Not while someone is using the hotspot: retrying or restarting would disturb them.
        if (WiFi.status() == WL_CONNECTED) {
            Serial.println("Wi-Fi found");
            rebootRequired = true; // start again as a normal, connected boot
        } else {
            retryWifi(HOTSPOT_RETRY_MS);
        }
    }
}

// The Wi-Fi library gives up after a refused login, unless that was the first failure since
// starting. Without this the display would then stay offline until it's restarted.
void SplitFlapWebServer::retryWifi(unsigned long interval) {
    // The library reports idle only after joining, while waiting for an address (never while
    // scanning or logging in): don't cut that short
    if (WiFi.status() == WL_IDLE_STATUS && interval < WIFI_ADDRESS_MS) interval = WIFI_ADDRESS_MS;
    if (millis() - lastWifiAttempt < interval) return;
    lastWifiAttempt = millis();
    Serial.println("Retrying Wi-Fi");
    WiFi.reconnect();
}

bool SplitFlapWebServer::loadWiFiCredentials() {
    // Allow WIFI_SSID and WIFI_PASS to be overridden by compile-time definitions
    String ssid = String(WIFI_SSID).isEmpty() ? settings.getString("ssid") : String(WIFI_SSID);
    String password = String(WIFI_PASS).isEmpty() ? settings.getString("password") : String(WIFI_PASS);

    if (ssid != "" && password != "") {
        Serial.println("Wi-Fi credentials loaded successfully.");
        Serial.print("Connecting to Network: ");
        Serial.println(ssid);
        WiFi.mode(WIFI_STA);
#ifdef WIFI_TX_POWER
        delay(100);
        WiFi.setTxPower((wifi_power_t) WIFI_TX_POWER);
#endif
        WiFi.begin(ssid.c_str(), password.c_str());
        return true; // Return true if credentials exist
    }
    return false;    // Return false if no credentials were found
}

void SplitFlapWebServer::checkRebootRequired() {
    if (rebootRequired) {
        Serial.println("Reboot required. Restarting...");
        delay(1000);
        ESP.restart();
    }
}

void SplitFlapWebServer::handleOta() {
    ArduinoOTA.handle();
}
void SplitFlapWebServer::enableOta() {
    // Skip OTA initialisation if no password is set
    if (settings.getString("otaPass") == "") {
        return;
    }

    ArduinoOTA.setHostname(settings.getString("mdns").c_str()); // otherwise mdns name gets overwritten with default
    ArduinoOTA.setPassword(settings.getString("otaPass").c_str());

    ArduinoOTA
        .onStart([]() {
        String type;
        if (ArduinoOTA.getCommand() == U_FLASH) {
            type = "sketch";
        } else {            // U_LITTLEFS
            type = "filesystem";
            LittleFS.end(); // Unmount the filesystem before update
        }
        Serial.println("Start updating " + type);
    })
        .onEnd([]() {
        Serial.println("\nEnd");
        LittleFS.begin(); // Remount filesystem
    })
        .onProgress([](unsigned int progress, unsigned int total) {
        Serial.printf("Progress: %u%%\r", (progress / (total / 100)));
    }).onError([](ota_error_t error) {
        Serial.printf("Error[%u]: ", error);
        LittleFS.begin(); // Remount filesystem
        if (error == OTA_AUTH_ERROR) {
            Serial.println("Auth Failed");
        } else if (error == OTA_BEGIN_ERROR) {
            Serial.println("Begin Failed");
        } else if (error == OTA_CONNECT_ERROR) {
            Serial.println("Connect Failed");
        } else if (error == OTA_RECEIVE_ERROR) {
            Serial.println("Receive Failed");
        } else if (error == OTA_END_ERROR) {
            Serial.println("End Failed");
        }
    });

    ArduinoOTA.begin();
    Serial.println("OTA Initialized");
}

bool SplitFlapWebServer::connectToWifi() {
    wifiConfigured = loadWiFiCredentials();
    if (wifiConfigured) {
        unsigned long startAttemptTime = millis();
        lastWifiAttempt = startAttemptTime;
        const unsigned long timeout = 20000; // 20 seconds
        unsigned long lastPrintTime = startAttemptTime;

        while (WiFi.status() != WL_CONNECTED) {
            backgroundTick();
            if (millis() - startAttemptTime >= timeout) {
                Serial.println("_");
                Serial.println("Wi-Fi connection failed! Timeout reached.");
                return false; // Return false if unable to connect within the timeout
            }
            retryWifi(WIFI_RETRY_MS);
            if ((millis() - lastPrintTime) > 1000) {
                Serial.print(".");
                lastPrintTime = millis();
            }
            yield();
        }

        // connected succesfully
        connectionMode = 1;
        WiFi.softAPdisconnect(); // Turns off SoftAP mode only after connected to
        // actual network
        WiFi.setAutoReconnect(true);
        WiFi.persistent(true); // Saves Wi-Fi settings to flash memory
        WiFi.setSleep(false);
        Serial.println("Connected to Wi-Fi!");
        Serial.println("IP Address: http://" + WiFi.localIP().toString());
        return true;
    }
    return false;
}

void SplitFlapWebServer::startAccessPoint() {
    connectionMode = 0;
    const char *apSSID = AP_SSID;
    WiFi.softAP(apSSID);
#ifdef WIFI_TX_POWER
    delay(100);
    WiFi.setTxPower((wifi_power_t) WIFI_TX_POWER);
#endif
    Serial.println("AP Mode Started!");
    Serial.println("Connect to: " + String(apSSID));
    Serial.println("AP IP Address: http://" + WiFi.softAPIP().toString());
}

void fourOhFour(AsyncWebServerRequest *request) {
    Serial.println("Request: " + request->url());
    Serial.println("Method: " + String(request->methodToString()));
    request->send(404);
}

void SplitFlapWebServer::endMDNS() {
    MDNS.end();
    Serial.println("mDNS responder stopped");
}

void SplitFlapWebServer::startMDNS() {
    if (! MDNS.begin(settings.getString("mdns").c_str())) {
        Serial.println("Error setting up MDNS responder!");
        while (1) {
            delay(1000);
        }
    }

    Serial.println("mDNS: http://" + settings.getString("mdns") + ".local");
}

static void sendError(AsyncWebServerRequest *request, int status, const String &message) {
    JsonDocument response;
    response["type"] = "error";
    response["message"] = message;
    request->send(status, "application/json", response.as<String>());
}

// Shown instead of the pages when the filesystem image isn't on the board, which is what
// `pio run -t upload` without `uploadfs` leaves behind.
static const char MISSING_PAGES[] =
    "<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>" "<title>Split Flap Display</title>" "<body style='font-family:sans-serif;max-width:32em;margin:2em auto;padding:0 1em'>" "<h1>Web pages not installed</h1>" "<p>The firmware on this display is running, but its web pages are missing.</p>" "<p>Install them with the <a href='https://drewferg11.github.io/Split-Flap-Display/firmware/install-web-flasher/'>" "web flasher</a>: choose <b>Update Firmware Only</b>, which keeps your settings.</p>" "<p>Building it yourself? Run <code>pio run -t uploadfs</code>.</p>";

void SplitFlapWebServer::startWebServer() {
    // Runs before every handler, so a new one is protected too. Reading needs no password.
    server.addMiddleware([this](AsyncWebServerRequest *request, ArMiddlewareNext next) {
        if (request->method() != HTTP_GET && request->method() != HTTP_HEAD) {
            String adminPass = settings.getString("adminPass");
            const AsyncWebHeader *entered = request->getHeader("X-Admin-Password");
            if (adminPass != "" && (! entered || entered->value() != adminPass)) {
                return sendError(request, 401, "Admin password required");
            }
        }
        next();
    });

    server.on("/", HTTP_GET, [this](AsyncWebServerRequest *request) { request->redirect("/index.html"); });

    // Without the pages the API below must still start: it used to be skipped along with
    // them, which left the display with no web server at all.
    int pages = 0;
    File root = LittleFS.open("/");
    File file = root && root.isDirectory() ? root.openNextFile() : File();
    while (file) {
        if (String(file.name()).endsWith(".gz")) {
            const char *filename = file.name();
            String tempFilename = (String("/") + String(filename));
            tempFilename.replace(".gz", "");
            filename = tempFilename.c_str();

            server.serveStatic(filename, LittleFS, filename, "max-age=600");
            pages++;
        }
        file = root.openNextFile();
    }
    if (pages == 0) {
        Serial.println("[ERROR] No web pages on the filesystem: showing how to install them");
        for (const char *page : {"/index.html", "/settings.html"}) {
            server.on(page, HTTP_GET, [](AsyncWebServerRequest *request) {
                request->send(200, "text/html", MISSING_PAGES);
            });
        }
    }

    server.on("/settings", HTTP_GET, [this](AsyncWebServerRequest *request) {
        JsonDocument response = settings.toJson();
        hideSecrets(response);
        request->send(200, "application/json", response.as<String>());
    });

    server.on("/version", HTTP_GET, [](AsyncWebServerRequest *request) {
        JsonDocument response;
        response["version"] = FIRMWARE_VERSION;
        String output;
        serializeJson(response, output);
        request->send(200, "application/json", output);
    });

    server.on("/settings/reset", HTTP_POST, [this](AsyncWebServerRequest *request) {
        settings.reset();

        JsonDocument response;
        response["message"] = "Settings reset successfully! Reconnect to the " + String(AP_SSID) + " network";
        response["persistent"] = true;

        request->send(200, "application/json", response.as<String>());

        this->attemptReconnect = true;
    });

    server.addHandler(
        new AsyncCallbackJsonWebHandler("/settings", [this](AsyncWebServerRequest *request, JsonVariant &json) {
        if (request->method() != HTTP_POST) {
            return request->send(405, "application/json", "{\"error\":\"Method Not Allowed\"}");
        }

        Serial.println("Received settings update request");
        JsonDocument loggedSettings;
        if (loggedSettings.set(json)) {
            redactSecrets(loggedSettings);
            if (! loggedSettings.overflowed()) {
                Serial.println(loggedSettings.as<String>());
            }
        }

        bool rebootRequired = false;
        bool reconnect = false;
        JsonDocument response;
        response["message"] = "Settings saved successfully!";

        // TODO Refactor this it's gross
        if ((json["ssid"].is<String>() && json["ssid"].as<String>() != settings.getString("ssid")) ||
            (json["password"].is<String>() && json["password"].as<String>() != settings.getString("password"))) {
            reconnect = true;
            response["message"] = "Settings updated successfully, Network " "settings have changed, reconnect to the " +
                json["ssid"].as<String>() + " network";
        }

        if (json["otaPass"].is<String>() && json["otaPass"].as<String>() != settings.getString("otaPass")) {
            rebootRequired = true;
            response["message"] = "Settings updated successfully, OTA Password has changed. Rebooting...";
        }

        // Compared as text: the settings page sends a number that was typed in as text
        JsonDocument saved = settings.toJson();
        auto changed = [&](const char *key) {
            return ! json[key].isNull() && ! saved[key].isNull() && json[key].as<String>() != saved[key].as<String>();
        };
        // Only read when the display starts
        static const char *const hardwareKeys[] = {
            "wireAddresses",
            "wireOffsets",
            "wire1Addresses",
            "wire1Offsets",
            "sdaPin",
            "sclPin",
            "sda2Pin",
            "scl2Pin",
            "charset",
            "magnetPosition",
            "displayOffset",
            "stepsPerRot",
            "maxVel"
        };
        if (std::any_of(std::begin(hardwareKeys), std::end(hardwareKeys), changed)) {
            rebootRequired = true;
            response["message"] = "Hardware settings changed. Rebooting to apply...";
        }

        if (json["mdns"].is<String>() && json["mdns"].as<String>() != settings.getString("mdns")) {
            reconnect = true;
            response["message"] =
                "Settings updated successfully, mDNS name has changed, " "automatically redirecting to http://" +
                json["mdns"].as<String>() + ".local...";
            response["redirect"] = "http://" + json["mdns"].as<String>() + ".local/settings.html";
        }

        if ((json["mqtt_server"].is<String>() &&
             json["mqtt_server"].as<String>() != settings.getString("mqtt_server")) ||
            (json["mqtt_port"].is<int>() && json["mqtt_port"].as<int>() != settings.getInt("mqtt_port")) ||
            (json["mqtt_user"].is<String>() && json["mqtt_user"].as<String>() != settings.getString("mqtt_user")) ||
            (json["mqtt_pass"].is<String>() && json["mqtt_pass"].as<String>() != settings.getString("mqtt_pass"))) {
            response["message"] = "Mqtt settings have changed, reconnecting...";
            reconnect = true;
        }

        if (! settings.fromJson(json)) {
            response["message"] = settings.getLastValidationError();
            response["type"] = "error";
            response["errors"]["key"] = settings.getLastValidationKey();
            response["errors"]["message"] = settings.getLastValidationError();
            return request->send(400, "application/json", response.as<String>());
        }

        response["type"] = "success";
        response["persistent"] = reconnect;

        request->send(200, "application/json", response.as<String>());

        this->rebootRequired = rebootRequired;
        this->attemptReconnect = reconnect;
    })
    );

    server.addHandler(
        new AsyncCallbackJsonWebHandler("/text", [this](AsyncWebServerRequest *request, JsonVariant &json) {
        if (request->method() != HTTP_POST) {
            return request->send(405, "application/json", "{\"error\":\"Method Not Allowed\"}");
        }

        Serial.println("Received text update request");
        Serial.println(json.as<String>());

        JsonDocument response;

        if (! json["mode"].is<String>()) {
            response["message"] = "Invalid mode";
            response["type"] = "error";
            return request->send(400, "application/json", response.as<String>());
        }

        String mode = json["mode"].as<String>();
        centering = json["center"].is<bool>() ? (json["center"].as<bool>() ? 1 : 0) : 0;

        auto buildCsv = [this](JsonArray arr) -> String {
            String csv = "";
            for (JsonVariant v : arr) {
                csv += decodeURIComponent(v.as<String>()) + ",";
            }
            if (csv.length() > 0) csv.remove(csv.length() - 1);
            return csv;
        };

        if (mode == "single") {
            if (! json["words"].is<JsonArray>()) {
                response["message"] = "Invalid words array";
                response["type"] = "error";
                return request->send(400, "application/json", response.as<String>());
            }
            this->setInputString(decodeURIComponent(json["words"][0].as<String>()));
            this->setMode(0);
            this->writtenString = "";

        } else if (mode == "multiple") {
            if (! json["words"].is<JsonArray>()) {
                response["message"] = "Invalid words array";
                response["type"] = "error";
                return request->send(400, "application/json", response.as<String>());
            }
            float delay = json["delay"].as<float>();
            if (delay < 1) {
                response["message"] = "Delay must be at least 1 second";
                response["type"] = "error";
                return request->send(400, "application/json", response.as<String>());
            }
            this->setMultiDelay(delay * 1000);
            JsonArray arr = json["words"].as<JsonArray>();
            this->setMultiInputString(buildCsv(arr));
            this->numMultiWords = arr.size();
            this->inputString = "";
            this->setMode(1);
            this->writtenString = "";

        } else if (mode == "dual-single") {
            if (! json["row1"].is<String>() || ! json["row2"].is<String>()) {
                response["message"] = "Invalid row1 or row2";
                response["type"] = "error";
                return request->send(400, "application/json", response.as<String>());
            }
            {
                std::lock_guard<std::mutex> guard(dualRowsLock);
                this->dualRow1String = decodeURIComponent(json["row1"].as<String>());
                this->dualRow2String = decodeURIComponent(json["row2"].as<String>());
            }
            this->inputString = "";
            this->setMode(7);
            this->writtenString = "";

        } else if (mode == "dual-multiple") {
            if (! json["words"].is<JsonArray>()) {
                response["message"] = "Invalid words array";
                response["type"] = "error";
                return request->send(400, "application/json", response.as<String>());
            }
            float delay = json["delay"].as<float>();
            if (delay < 1) {
                response["message"] = "Delay must be at least 1 second";
                response["type"] = "error";
                return request->send(400, "application/json", response.as<String>());
            }
            this->setMultiDelay(delay * 1000);
            JsonArray arr = json["words"].as<JsonArray>();
            String words = buildCsv(arr);
            {
                std::lock_guard<std::mutex> guard(dualRowsLock);
                this->setMultiInputString(words);
                this->numMultiWords = arr.size();
                this->multiWordCurrentIndex = 0;
            }
            this->inputString = "";
            this->setMode(8);
            this->writtenString = "";

        } else if (mode == "accuracy") {
            float delay = json["delay"].as<float>();
            if (delay < 1) {
                response["message"] = "Delay must be at least 1 second";
                response["type"] = "error";
                return request->send(400, "application/json", response.as<String>());
            }
            int stepSize = json["stepSize"].as<int>();
            if (stepSize < 1) stepSize = 1;
            this->accuracyCharIndex = 0;
            this->accuracyDelay = (int) (delay * 1000);
            this->accuracyStepSize = stepSize;
            this->lastAccuracyStepTime = 0;
            this->inputString = "";
            this->setMode(9);
            this->writtenString = "";

        } else {
            response["message"] = "Unknown mode: " + mode;
            response["type"] = "error";
            return request->send(400, "application/json", response.as<String>());
        }
        response["message"] = "Text updated successfully!";
        response["type"] = "success";
        request->send(200, "application/json", response.as<String>());
    })
    );

    registerCalibrationRoutes();

    server.onNotFound(fourOhFour);

    server.begin();
}

String SplitFlapWebServer::decodeURIComponent(String encodedString) {
    String decodedString = encodedString;
    // Replace common URL-encoded characters with their actual symbols
    decodedString.replace("%20", " ");  // space
    decodedString.replace("%21", "!");  // exclamation mark
    decodedString.replace("%22", "\""); // double quote
    decodedString.replace("%23", "#");  // hash
    decodedString.replace("%24", "$");  // dollar sign
    decodedString.replace("%25", "%");  // percent
    decodedString.replace("%26", "&");  // ampersand
    decodedString.replace("%27", "'");  // single quote
    decodedString.replace("%28", "(");  // left parenthesis
    decodedString.replace("%29", ")");  // right parenthesis
    decodedString.replace("%2A", "*");  // asterisk
    decodedString.replace("%2B", "+");  // plus
    decodedString.replace("%2C", ",");  // comma
    decodedString.replace("%2D", "-");  // hyphen
    decodedString.replace("%2E", ".");  // period
    decodedString.replace("%2F", "/");  // forward slash
    decodedString.replace("%3A", ":");  // colon
    decodedString.replace("%3B", ";");  // semicolon
    decodedString.replace("%3C", "<");  // less than
    decodedString.replace("%3D", "=");  // equal sign
    decodedString.replace("%3E", ">");  // greater than
    decodedString.replace("%3F", "?");  // question mark
    decodedString.replace("%40", "@");  // at symbol
    decodedString.replace("%5B", "[");  // left bracket
    decodedString.replace("%5C", "\\"); // backslash
    decodedString.replace("%5D", "]");  // right bracket
    decodedString.replace("%5E", "^");  // caret
    decodedString.replace("%5F", "_");  // underscore
    decodedString.replace("%60", "`");  // grave accent
    decodedString.replace("%7B", "{");  // left brace
    decodedString.replace("%7C", "|");  // vertical bar
    decodedString.replace("%7D", "}");  // right brace
    decodedString.replace("%7E", "~");  // tilde

    return decodedString;
}

void SplitFlapWebServer::sendCalibration(AsyncWebServerRequest *request) {
    JsonDocument response;
    response["busy"] = display->isCalibrationBusy();
    response["completed"] = display->getCalibrationCount();
    response["moves"] = display->getMoveCount();
    JsonArray list = response["modules"].to<JsonArray>();
    for (int i = 0; i < display->getNumModules(); i++) {
        const SplitFlapModule &module = display->getModule(i);
        const ModuleCalibration &calibration = module.getCalibration();
        const ModuleStats &stats = module.getStats();
        JsonObject entry = list.add<JsonObject>();
        entry["index"] = i;
        entry["enabled"] = calibration.enabled;
        entry["stepsPerRot"] = calibration.stepsPerRot;
        JsonArray flaps = entry["flaps"].to<JsonArray>();
        for (int c = 0; c < calibration.numChars; c++) flaps.add((int) calibration.flapSteps[c]);
        entry["homed"] = module.isHomed();
        entry["position"] = module.getPosition();
        entry["magnetPosition"] = module.getMagnetPosition();
        entry["maxError"] = stats.maxError;
        entry["lastRevolution"] = stats.lastRevolution;
        entry["missedMagnets"] = stats.missedMagnets;
        entry["homingFailures"] = stats.homingFailures;
        entry["i2cErrors"] = stats.i2cErrors;
    }
    request->send(200, "application/json", response.as<String>());
}

void SplitFlapWebServer::registerCalibrationRoutes() {
    // {"action":"home"} or {"action":"jog","steps":[one per module]}, optional "speed" in RPM.
    // Registered before /calibration, whose handler would also match this longer path.
    server.addHandler(
        new AsyncCallbackJsonWebHandler("/calibration/move", [this](AsyncWebServerRequest *request, JsonVariant &json) {
        if (request->method() != HTTP_POST) return sendError(request, 405, "Method Not Allowed");
        if (! display) return sendError(request, 503, "Display not ready");

        SplitFlapDisplay::CalibrationRequest command;
        if (json["speed"].is<float>()) command.speed = json["speed"].as<float>();
        String action = json["action"].as<String>();
        if (action == "home") {
            command.action = SplitFlapDisplay::CalibrationAction::Home;
        } else if (action == "jog") {
            command.action = SplitFlapDisplay::CalibrationAction::Jog;
            JsonArray steps = json["steps"].as<JsonArray>();
            if ((int) steps.size() != display->getNumModules()) {
                return sendError(request, 400, "steps needs one value per module");
            }
            for (int i = 0; i < display->getNumModules(); i++) {
                command.steps[i] = steps[i].as<int>();
                if (command.steps[i] < 0 || command.steps[i] >= display->getModule(i).getStepsPerRot()) {
                    return sendError(request, 400, "steps must be within one forward rotation");
                }
            }
        } else {
            return sendError(request, 400, "Unknown action");
        }
        if (! display->requestCalibration(command)) return sendError(request, 409, "Busy");
        request->send(202, "application/json", "{\"type\":\"success\"}");
    })
    );

    server.on("/calibration", HTTP_GET, [this](AsyncWebServerRequest *request) {
        if (! display) return sendError(request, 503, "Display not ready");
        sendCalibration(request);
    });

    // {"modules":[{"index":0,"enabled":true,"stepsPerRot":2048,"flaps":[...]}]}. Fields left out keep
    // their value, and the reply from GET /calibration can be posted back to restore it.
    server.addHandler(
        new AsyncCallbackJsonWebHandler("/calibration", [this](AsyncWebServerRequest *request, JsonVariant &json) {
        if (request->method() != HTTP_POST) return sendError(request, 405, "Method Not Allowed");
        if (! display) return sendError(request, 503, "Display not ready");
        if (! json["modules"].is<JsonArray>()) return sendError(request, 400, "Invalid modules array");

        SplitFlapDisplay::CalibrationRequest command;
        command.action = SplitFlapDisplay::CalibrationAction::Apply;
        for (JsonVariant entry : json["modules"].as<JsonArray>()) {
            int index = entry["index"].is<int>() ? entry["index"].as<int>() : -1;
            if (index < 0 || index >= display->getNumModules()) return sendError(request, 400, "Unknown module index");
            ModuleCalibration calibration = display->getModule(index).getCalibration();
            if (entry["enabled"].is<bool>()) calibration.enabled = entry["enabled"].as<bool>();
            if (entry["stepsPerRot"].is<int>()) calibration.stepsPerRot = entry["stepsPerRot"].as<int>();
            if (entry["flaps"].is<JsonArray>()) {
                JsonArray flaps = entry["flaps"].as<JsonArray>();
                if (flaps.size() != 0 && (int) flaps.size() != display->getCharsetSize()) {
                    return sendError(request, 400, "flaps needs one value per character");
                }
                calibration.numChars = flaps.size();
                for (int c = 0; c < calibration.numChars; c++) {
                    // Checked before storing: a larger number would wrap around and could look valid
                    if (! flaps[c].is<int16_t>()) return sendError(request, 400, "Invalid flap position");
                    calibration.flapSteps[c] = flaps[c].as<int16_t>();
                }
            }
            const char *problem = validateModuleCalibration(calibration);
            if (problem) return sendError(request, 400, "Module " + String(index) + ": " + problem);
            command.calibrations[index] = calibration;
            command.hasCalibration[index] = true;
        }
        if (! display->requestCalibration(command)) return sendError(request, 409, "Busy");
        request->send(202, "application/json", "{\"type\":\"success\"}");
    })
    );
}
