#include "Configuration.h"

#include <SplitFlapWebServer.h>
#include <atomic>
#include <gtest/gtest.h>
#include <memory>
#include <thread>
class WebCommandTest : public testing::Test {
  protected:
    JsonSettings settings = configuration("config");
    std::unique_ptr<SplitFlapWebServer> web;
    void SetUp() override {
        Preferences::storage.clear();
        Preferences::openSessions = 0;
        fakeMillis = 0;
        WiFi = WiFiFake{};
        LittleFS = LittleFSFake{};
        ArduinoOTA = OTAFake{};
        ESP = EspFake{};
        configuredTimezone = "";
        web = std::make_unique<SplitFlapWebServer>(settings);
        web->startWebServer();
    }
    AsyncWebServerRequest
    request(const char *path, const char *json, int method = HTTP_POST, const char *adminPassword = nullptr) {
        return AsyncWebServer::active->request(path, json, method, adminPassword);
    }
};
TEST_F(WebCommandTest, SingleAndMultipleCommandsUpdateRealApplicationState) {
    auto one = request("/text", R"({"mode":"single","words":["HELLO%20WORLD"],"center":true})");
    ASSERT_EQ(one.status, 200);
    EXPECT_EQ(web->getMode(), 0);
    EXPECT_STREQ(web->getInputString().c_str(), "HELLO WORLD");
    EXPECT_TRUE(web->getCentering());
    auto many = request("/text", R"({"mode":"multiple","words":["ONE","TWO"],"delay":2})");
    ASSERT_EQ(many.status, 200);
    EXPECT_EQ(web->getMode(), 1);
    EXPECT_EQ(web->getNumMultiWords(), 2);
    EXPECT_EQ(web->getMultiWordDelay(), 2000);
    EXPECT_STREQ(web->getMultiInputString().c_str(), "ONE,TWO");
}
TEST_F(WebCommandTest, InvalidModesWordsAndShortDelaysAreRejected) {
    for (const char *json :
         {R"({})",
          R"({"mode":"bogus"})",
          R"({"mode":"single","words":"A"})",
          R"({"mode":"multiple","words":["A"],"delay":0})",
          R"({"mode":"dual-single","row1":"TOP"})"}) {
        auto response = request("/text", json);
        EXPECT_EQ(response.status, 400) << json;
    }
}
TEST_F(WebCommandTest, CommonUppercaseEscapesAreDecoded) {
    ASSERT_EQ(request("/text", R"({"mode":"single","words":["A%2FB%20%26%21"]})").status, 200);
    EXPECT_STREQ(web->getInputString().c_str(), "A/B &!");
}
TEST_F(WebCommandTest, SettingsOnlyTriggerRequiredLifecycleChanges) {
    EXPECT_EQ(request("/settings", R"({"name":"New"})").status, 200);
    EXPECT_FALSE(web->getAttemptReconnect());
    EXPECT_EQ(request("/settings", R"({"mqtt_server":"broker.test"})").status, 200);
    EXPECT_TRUE(web->getAttemptReconnect());
    web->setAttemptReconnect(false);
    EXPECT_EQ(request("/settings", R"({"sdaPin":9,"sclPin":9})").status, 400);
    EXPECT_FALSE(web->getAttemptReconnect());
    EXPECT_EQ(settings.getInt("sdaPin"), 8);
    EXPECT_EQ(request("/settings", R"({"otaPass":"secret"})").status, 200);
    web->checkRebootRequired();
    EXPECT_EQ(ESP.restarts, 1);
}
TEST_F(WebCommandTest, SavedPasswordsAreNamedButNeverSent) {
    settings.putString("password", "wifi-secret");
    settings.putString("mqtt_pass", "mqtt-secret");
    auto response = request("/settings", "", HTTP_GET);
    ASSERT_EQ(response.status, 200);
    EXPECT_EQ(std::string(response.body.c_str()).find("secret"), std::string::npos);
    JsonDocument page;
    deserializeJson(page, response.body);
    EXPECT_EQ(page["savedPasswords"].as<String>(), R"(["password","mqtt_pass"])");
    EXPECT_TRUE(page["otaPass"].isNull());
    EXPECT_STREQ(page["name"].as<String>().c_str(), "Default");

    // Saving what the page got keeps them, and restarts or reconnects nothing
    EXPECT_EQ(request("/settings", page.as<String>().c_str()).status, 200);
    EXPECT_STREQ(settings.getString("password").c_str(), "wifi-secret");
    EXPECT_STREQ(settings.getString("mqtt_pass").c_str(), "mqtt-secret");
    EXPECT_FALSE(web->getAttemptReconnect());
    web->checkRebootRequired();
    EXPECT_EQ(ESP.restarts, 0);

    // An empty one removes it
    EXPECT_EQ(request("/settings", R"({"mqtt_pass":""})").status, 200);
    EXPECT_STREQ(settings.getString("mqtt_pass").c_str(), "");
}
TEST_F(WebCommandTest, EveryChangeNeedsTheAdminPasswordOnceSet) {
    const char *text = R"({"mode":"single","words":["NEW"]})";
    EXPECT_EQ(request("/text", R"({"mode":"single","words":["OLD"]})").status, 200);
    EXPECT_EQ(request("/settings", R"({"adminPass":"s3cret!"})").status, 200);

    for (const char *path : {"/text", "/settings", "/settings/reset", "/calibration", "/calibration/move", "/later"}) {
        for (const char *wrong : {(const char *) nullptr, "", "S3cret!", "s3cret"}) {
            auto refused = request(path, text, HTTP_POST, wrong);
            EXPECT_EQ(refused.status, 401) << path;
            EXPECT_STREQ(refused.body.c_str(), R"({"type":"error","message":"Admin password required"})");
        }
    }
    EXPECT_STREQ(web->getInputString().c_str(), "OLD");
    EXPECT_STREQ(settings.getString("adminPass").c_str(), "s3cret!");

    // Reading stays open, and never has the password in it
    auto page = request("/settings", "", HTTP_GET);
    EXPECT_EQ(page.status, 200);
    EXPECT_EQ(std::string(page.body.c_str()).find("s3cret!"), std::string::npos);
    EXPECT_NE(std::string(page.body.c_str()).find(R"("savedPasswords":["adminPass"])"), std::string::npos);

    EXPECT_EQ(request("/text", text, HTTP_POST, "s3cret!").status, 200);
    EXPECT_STREQ(web->getInputString().c_str(), "NEW");
    EXPECT_EQ(request("/settings", R"({"adminPass":""})", HTTP_POST, "s3cret!").status, 200);
    EXPECT_EQ(request("/text", text).status, 200);
}
// A browser sends a plain form post to any address, so without this check any web page could
// reset a display that has no admin password.
TEST_F(WebCommandTest, ChangesSentFromAnotherSitesPageAreRefused) {
    auto &server = *AsyncWebServer::active;
    const char *text = R"({"mode":"single","words":["NEW"]})";
    EXPECT_EQ(request("/text", R"({"mode":"single","words":["OLD"]})").status, 200);
    settings.putString("name", "Kept");

    for (const char *origin :
         {"http://evil.example", "https://clock.local.evil.example", "http://clock.local:8080", "null", ""}) {
        server.browserHeaders["Origin"] = {origin};
        for (const char *path : {"/settings/reset", "/text", "/settings", "/calibration", "/calibration/move"}) {
            auto refused = request(path, text);
            EXPECT_EQ(refused.status, 403) << origin << " " << path;
            EXPECT_STREQ(refused.body.c_str(), R"({"type":"error","message":"Requests from other sites are refused"})");
        }
        EXPECT_EQ(request("/settings", "", HTTP_GET).status, 200) << origin; // reading stays open
    }
    EXPECT_STREQ(web->getInputString().c_str(), "OLD");
    EXPECT_STREQ(settings.getString("name").c_str(), "Kept");

    // The display's own pages, by name or by address, and clients that send no Origin
    for (const char *origin : {"http://clock.local", "http://CLOCK.local"}) {
        server.browserHeaders["Origin"] = {origin};
        EXPECT_EQ(request("/text", text).status, 200) << origin;
    }
    server.hostName = "192.168.4.1";
    server.browserHeaders["Origin"] = {"http://192.168.4.1"};
    EXPECT_EQ(request("/text", text).status, 200);
    server.browserHeaders["Origin"] = {"http://clock.local"};
    EXPECT_EQ(request("/text", text).status, 403); // the Host the browser used is what counts
    server.hostName = "";
    EXPECT_EQ(request("/text", text).status, 403); // an Origin with no Host to compare it to
    server.browserHeaders.clear();
    EXPECT_EQ(request("/settings/reset", "").status, 200);
}
TEST_F(WebCommandTest, AdminPasswordsThatAHeaderCannotCarryAreRefused) {
    std::string longest(64, 'x');
    for (const std::string &bad : std::vector<std::string>{
             "\"two words\"", "\"gr\u00fcn\"", "\"a\\nb\"", "null", "12", "\"x" + longest + "\""
         }) {
        auto response = request("/settings", ("{\"name\":\"New\",\"adminPass\":" + bad + "}").c_str());
        EXPECT_EQ(response.status, 400) << bad;
        EXPECT_NE(std::string(response.body.c_str()).find(R"("key":"adminPass")"), std::string::npos) << bad;
    }
    EXPECT_STREQ(settings.getString("adminPass").c_str(), "");
    EXPECT_STREQ(settings.getString("name").c_str(), "Default");
    EXPECT_EQ(request("/settings", ("{\"adminPass\":\"" + longest + "\"}").c_str()).status, 200);
    EXPECT_EQ(request("/text", R"({"mode":"single","words":["A"]})", HTTP_POST, longest.c_str()).status, 200);
}
TEST_F(WebCommandTest, HardwareSettingsRestartTheDisplayOnlyWhenTheyChange) {
    auto restarts = [&](const char *json) {
        ESP.restarts = 0;
        EXPECT_EQ(request("/settings", json).status, 200) << json;
        web->checkRebootRequired();
        return ESP.restarts;
    };
    // The page sends every setting back, and those that were typed in as text
    EXPECT_EQ(restarts(settings.toJson().as<String>().c_str()), 0);
    EXPECT_EQ(restarts(R"({"notASetting":"1"})"), 0);
    for (const char *json :
         {R"({"displayOffset":"-20"})",
          R"({"magnetPosition":"700"})",
          R"({"stepsPerRot":"2050"})",
          R"({"maxVel":"12.5"})",
          R"({"charset":48})",
          R"({"sdaPin":"5"})",
          R"({"wireOffsets":"0,-5,0,0"})"}) {
        EXPECT_EQ(restarts(json), 1) << json;
        EXPECT_EQ(restarts(json), 0) << json << " again";
    }
    EXPECT_EQ(settings.getInt("displayOffset"), -20);
    EXPECT_EQ(restarts(settings.toJson().as<String>().c_str()), 0);
}
TEST_F(WebCommandTest, IncorrectHttpMethodIsRejected) {
    EXPECT_EQ(request("/text", R"({"mode":"single","words":["A"]})", HTTP_GET).status, 405);
}

TEST_F(WebCommandTest, ResetEndpointRestoresDefaultsAndRequestsReconnect) {
    settings.putString("name", "Changed");
    EXPECT_EQ(request("/settings/reset", "{}").status, 200);
    EXPECT_STREQ(settings.getString("name").c_str(), "Default");
    EXPECT_TRUE(web->getAttemptReconnect());
}

TEST_F(WebCommandTest, MissingCredentialsFallBackWithoutWaitingForTimeout) {
    EXPECT_FALSE(web->connectToWifi());
    EXPECT_EQ(WiFi.beginCalls, 0);
    EXPECT_EQ(fakeMillis, 0u);
    web->startAccessPoint();
    EXPECT_TRUE(WiFi.ap);
}

TEST_F(WebCommandTest, WifiTimeoutAndReconnectUseRealNetworkLogic) {
    settings.putString("ssid", "network");
    settings.putString("password", "pass");
    WiFi.online = false;
    WiFi.statusTick = 1000;
    EXPECT_FALSE(web->connectToWifi());
    EXPECT_GE(fakeMillis, 20000u);
    WiFi.online = true;
    EXPECT_TRUE(web->connectToWifi());
    EXPECT_TRUE(WiFi.autoReconnect);
    WiFi.online = false;
    WiFi.statusTick = 0;
    WiFi.reconnects = 0;
    fakeMillis += 5000;
    web->checkWiFi();
    EXPECT_EQ(WiFi.reconnects, 1);
    web->checkWiFi(); // give that attempt time to finish
    EXPECT_EQ(WiFi.reconnects, 1);
    fakeMillis += 5000;
    web->checkWiFi();
    EXPECT_EQ(WiFi.reconnects, 2);
}
TEST_F(WebCommandTest, WifiIsRetriedDuringStartup) {
    settings.putString("ssid", "network");
    settings.putString("password", "pass");
    WiFi.online = false;
    WiFi.statusTick = 100;
    WiFi.onlineAfterReconnects = 2;
    EXPECT_TRUE(web->connectToWifi());
    EXPECT_LT(fakeMillis, 20000u);
}
TEST_F(WebCommandTest, WaitingForAnAddressIsNotInterrupted) {
    settings.putString("ssid", "network");
    settings.putString("password", "pass");
    WiFi.online = false;
    WiFi.statusTick = 100;
    WiFi.offlineStatus = WL_IDLE_STATUS;
    EXPECT_FALSE(web->connectToWifi());
    EXPECT_EQ(WiFi.reconnects, 0);
}
TEST_F(WebCommandTest, HotspotKeepsLookingForTheNetworkUnlessInUse) {
    settings.putString("ssid", "network");
    settings.putString("password", "pass");
    WiFi.online = false;
    WiFi.statusTick = 1000;
    EXPECT_FALSE(web->connectToWifi());
    web->startAccessPoint();
    WiFi.statusTick = 0;
    WiFi.reconnects = 0;
    fakeMillis += 30000;
    WiFi.hotspotUsers = 1;
    web->checkWiFi();
    EXPECT_EQ(WiFi.reconnects, 0);
    WiFi.hotspotUsers = 0;
    web->checkWiFi();
    web->checkWiFi();
    EXPECT_EQ(WiFi.reconnects, 1);
    web->checkRebootRequired();
    EXPECT_EQ(ESP.restarts, 0);
    WiFi.online = true;
    WiFi.hotspotUsers = 1; // joined while that attempt was running
    web->checkWiFi();
    web->checkRebootRequired();
    EXPECT_EQ(ESP.restarts, 0);
    WiFi.hotspotUsers = 0;
    web->checkWiFi();
    web->checkRebootRequired();
    EXPECT_EQ(ESP.restarts, 1);
}
TEST_F(WebCommandTest, HotspotWithoutANetworkSetUpNeverRetries) {
    WiFi.online = false;
    EXPECT_FALSE(web->connectToWifi());
    web->startAccessPoint();
    fakeMillis += 60000;
    web->checkWiFi();
    EXPECT_EQ(WiFi.reconnects, 0);
}
TEST_F(WebCommandTest, MissingTimezoneFileFallsBackToUtc) {
    settings.putString("timezone", "Local");
    web->setTimezone();
    EXPECT_EQ(configuredTimezone, "UTC0");
}
TEST_F(WebCommandTest, OtaRequiresAPasswordAndIsServicedWhenEnabled) {
    web->enableOta();
    EXPECT_FALSE(ArduinoOTA.begun);
    settings.putString("otaPass", "secret");
    web->enableOta();
    EXPECT_TRUE(ArduinoOTA.begun);
    web->handleOta();
    EXPECT_EQ(ArduinoOTA.handles, 1);
}
TEST_F(WebCommandTest, DualRowCommandPreservesEachRow) {
    ASSERT_EQ(request("/text", R"({"mode":"dual-single","row1":"TOP","row2":"BOTTOM"})").status, 200);
    EXPECT_EQ(web->getMode(), 7);
    String row1, row2;
    web->getDualRows(row1, row2);
    EXPECT_STREQ(row1.c_str(), "TOP");
    EXPECT_STREQ(row2.c_str(), "BOTTOM");
}
TEST_F(WebCommandTest, DualWordsAreShownInPairsFromTheStart) {
    const char *list = R"({"mode":"dual-multiple","delay":1,"words":["ONE","TWO","THREE"]})";
    String words;
    int index, count;
    ASSERT_EQ(request("/text", list).status, 200);
    for (int expected : {0, 2, 0, 2}) {
        web->takeDualWords(words, index, count);
        EXPECT_STREQ(words.c_str(), "ONE,TWO,THREE");
        EXPECT_EQ(count, 3);
        EXPECT_EQ(index, expected);
    }
    web->takeDualWords(words, index, count);
    request("/text", list); // a new list starts over
    web->takeDualWords(words, index, count);
    EXPECT_EQ(index, 0);
}
TEST_F(WebCommandTest, DualWordsAreNeverReadFromTwoDifferentLists) {
    const char *first = R"({"mode":"dual-multiple","delay":1,"words":["A","A"]})";
    const char *second = R"({"mode":"dual-multiple","delay":1,"words":["B","B","B","B"]})";
    request("/text", first);
    std::atomic<bool> done{false};
    std::thread sender([&] {
        for (int i = 0; i < 3000; ++i) request("/text", i % 2 ? first : second);
        done = true;
    });
    int mixed = 0;
    while (! done) {
        String words;
        int index, count;
        web->takeDualWords(words, index, count);
        if (std::string(words.c_str()) != (count == 2 ? "A,A" : "B,B,B,B") || index >= count) ++mixed;
    }
    sender.join();
    EXPECT_EQ(mixed, 0);
}
// The web server's task and the main loop use the rows at the same time
TEST_F(WebCommandTest, DualRowsAreNeverReadFromTwoDifferentMessages) {
    const char *first = R"({"mode":"dual-single","row1":"AAAAAAAA","row2":"AAAAAAAA"})";
    const char *second = R"({"mode":"dual-single","row1":"BBBBBBBB","row2":"BBBBBBBB"})";
    request("/text", first);
    std::atomic<bool> done{false};
    std::thread sender([&] {
        for (int i = 0; i < 3000; ++i) request("/text", i % 2 ? first : second);
        done = true;
    });
    int mixed = 0;
    while (! done) {
        String row1, row2;
        web->getDualRows(row1, row2);
        if (std::string(row1.c_str()) != row2.c_str()) ++mixed;
    }
    sender.join();
    EXPECT_EQ(mixed, 0);
}
TEST_F(WebCommandTest, CalibrationIsValidatedAppliedAndReadBack) {
    EXPECT_EQ(request("/calibration", "", HTTP_GET).status, 503); // before the display exists
    SplitFlapDisplay display(settings);
    display.init();
    web->setDisplay(&display);
    for (const char *json :
         {R"({})",
          R"({"modules":[{"index":99}]})",
          R"({"modules":[{"index":0,"stepsPerRot":5}]})",
          R"({"modules":[{"index":0,"stepsPerRot":2048,"flaps":[1,2,3]}]})"}) {
        EXPECT_EQ(request("/calibration", json).status, 400) << json;
    }
    // One flap position per character, the last being too big for 16 bits (wraps to 0), or not a number
    std::string flaps = R"({"modules":[{"index":0,"stepsPerRot":2048,"flaps":[)";
    for (int i = 1; i < display.getCharsetSize(); ++i) flaps += std::to_string(i) + ",";
    for (const char *last : {"65536", "\"7\"", "null"}) {
        EXPECT_EQ(request("/calibration", (flaps + last + "]}]}").c_str()).status, 400) << last;
    }
    EXPECT_FALSE(display.isCalibrationBusy());
    EXPECT_EQ(request("/calibration", (flaps + "2047]}]}").c_str()).status, 202);
    display.serviceCalibration();
    EXPECT_EQ(display.getModule(0).getCalibration().flapSteps[display.getCharsetSize() - 1], 2047);
    const char *valid = R"({"modules":[{"index":1,"stepsPerRot":2040},{"index":2,"enabled":false}]})";
    EXPECT_EQ(request("/calibration", valid).status, 202);
    EXPECT_EQ(request("/calibration", valid).status, 409); // one at a time
    display.serviceCalibration();
    EXPECT_EQ(display.getCalibrationCount(), 2u);
    EXPECT_EQ(display.getModule(1).getStepsPerRot(), 2040);
    EXPECT_FALSE(display.getModule(2).getCalibration().enabled);
    ModuleCalibration stored;
    ASSERT_TRUE(loadModuleCalibration(1, stored));
    EXPECT_EQ(stored.stepsPerRot, 2040);
    EXPECT_EQ(request("/calibration", "", HTTP_GET).status, 200);
}
TEST_F(WebCommandTest, CalibrationMovesNeedAForwardStepCountPerModule) {
    SplitFlapDisplay display(settings);
    display.init();
    web->setDisplay(&display);
    EXPECT_EQ(request("/calibration/move", R"({"action":"dance"})").status, 400);
    EXPECT_EQ(request("/calibration/move", R"({"action":"jog","steps":[1]})").status, 400);
    std::string steps = "5", bad = "-1";
    for (int i = 1; i < display.getNumModules(); ++i) {
        steps += ",5";
        bad += ",0";
    }
    EXPECT_EQ(request("/calibration/move", (R"({"action":"jog","steps":[)" + bad + "]}").c_str()).status, 400);
    const int before = display.getModule(0).getPosition();
    EXPECT_EQ(request("/calibration/move", (R"({"action":"jog","steps":[)" + steps + "]}").c_str()).status, 202);
    display.serviceCalibration();
    EXPECT_EQ(display.getModule(0).getPosition(), (before + 5) % 96);
}
