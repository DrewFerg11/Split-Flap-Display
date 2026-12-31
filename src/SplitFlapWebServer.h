#pragma once

#include "JsonSettings.h"
#include "SplitFlapDisplay.h"
#include "Version.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <ArduinoOTA.h>
#include <ESPAsyncWebServer.h>
#include <ESPmDNS.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <mutex>
#include <time.h>

class SplitFlapWebServer {
  public:
    SplitFlapWebServer(JsonSettings &settings);
    void init();
    void setTimezone();
    void checkRebootRequired();
    void setDisplay(SplitFlapDisplay *input) { display = input; } // enables the /calibration API

    // Wifi Connectivity
    bool loadWiFiCredentials();
    bool connectToWifi();
    bool getAttemptReconnect() const { return attemptReconnect; }
    void setAttemptReconnect(bool input) { attemptReconnect = input; }
    void startWebServer();
    void endMDNS();
    void startMDNS();
    void enableOta();
    void handleOta();
    void startAccessPoint();
    void checkWiFi();
    unsigned long getLastCheckWifiTime() { return lastCheckWifiTime; }
    void setLastCheckWifiTime(unsigned long input) { lastCheckWifiTime = input; }
    int getWifiCheckInterval() { return wifiCheckInterval; }

    // Mode
    int getMode();

    // Mode 0 - Single String
    // The texts below are set by the web server's task while the main loop reads them. Every
    // access copies under textLock: a String being reassigned frees the memory a concurrent
    // copy is still reading from.
    String getInputString() const {
        std::lock_guard<std::mutex> guard(textLock);
        return inputString;
    }
    String getWrittenString() const {
        std::lock_guard<std::mutex> guard(textLock);
        return writtenString;
    }
    void setWrittenString(String input) {
        std::lock_guard<std::mutex> guard(textLock);
        writtenString = input;
    }

    // Mode 1, Multi Input
    String getMultiInputString() const {
        std::lock_guard<std::mutex> guard(textLock);
        return multiInputString;
    }
    int getMultiWordDelay() const { return multiWordDelay; }
    unsigned long getLastSwitchMultiTime() { return lastSwitchMultiTime; }
    void setLastSwitchMultiTime(unsigned long input) { lastSwitchMultiTime = input; }
    int getMultiWordCurrentIndex() { return multiWordCurrentIndex; }
    void setMultiWordCurrentIndex(int input) { multiWordCurrentIndex = input; }
    int getNumMultiWords() const { return numMultiWords; }

    // Mode 2, Date
    // Function to get current minute as a string
    String getCurrentMinute();
    String getCurrentHour();
    String getDayPrefix(int n);
    String getMonthPrefix(int n);
    String getCurrentDay();
    unsigned long getLastCheckDateTime() { return lastCheckDateTime; }
    void setLastCheckDateTime(unsigned long input) { lastCheckDateTime = input; }
    int getDateCheckInterval() { return checkDateInterval; }

    // Mode 7, Dual Single / Mode 8, Dual Multi
    // Both rows of one message. The web server's task sets them while the main loop reads, so
    // reading them one at a time could pair a new row 1 with the old row 2.
    void getDualRows(String &row1, String &row2) {
        std::lock_guard<std::mutex> guard(textLock);
        row1 = dualRow1String;
        row2 = dualRow2String;
    }
    // The word list and which pair to show, moving on to the next pair. All under the lock, so a
    // new list can't be paired with the old one's length or position.
    void takeDualWords(String &words, int &index, int &count) {
        std::lock_guard<std::mutex> guard(textLock);
        words = multiInputString;
        index = multiWordCurrentIndex;
        count = numMultiWords;
        multiWordCurrentIndex = (index + 2 < count) ? index + 2 : 0;
    }

    // Mode 9, Accuracy Test
    int getAccuracyCharIndex() const { return accuracyCharIndex; }
    void setAccuracyCharIndex(int v) { accuracyCharIndex = v; }
    int getAccuracyDelay() const { return accuracyDelay; }
    int getAccuracyStepSize() const { return accuracyStepSize; }
    unsigned long getLastAccuracyStepTime() const { return lastAccuracyStepTime; }
    void setLastAccuracyStepTime(unsigned long v) { lastAccuracyStepTime = v; }

    int getCentering() { return centering; }

  private:
    JsonSettings &settings;
    SplitFlapDisplay *display = nullptr;

    void registerCalibrationRoutes();
    void sendCalibration(AsyncWebServerRequest *request);

    String decodeURIComponent(String encodedString);

    void setMode(int targetMode);
    void retryWifi(unsigned long interval);
    void setMultiDelay(int input) { multiWordDelay = input; }

    unsigned long lastCheckDateTime;
    int checkDateInterval;

    int connectionMode; // 0 is AP mode, 1 is Internet Mode
    int centering;      // whether to center text from custom imput

    int numMultiWords;
    unsigned long lastSwitchMultiTime;
    int multiWordDelay;
    int multiWordCurrentIndex;
    String multiInputString;     // latest multi input from user

    String inputString;          // latest single input from user
    String writtenString;        // string for whatever is currently written to the display
    mutable std::mutex textLock; // guards the five Strings here and what must match them
    String dualRow1String;       // row 1 text for dual single/multi modes
    String dualRow2String;       // row 2 text for dual single/multi modes

    int accuracyCharIndex;
    int accuracyDelay;
    int accuracyStepSize;
    unsigned long lastAccuracyStepTime;

    bool rebootRequired;
    bool attemptReconnect;
    unsigned long lastCheckWifiTime;
    unsigned long lastWifiAttempt = 0;
    // A network has been set up, whether or not it can be reached
    bool wifiConfigured = false;
    int wifiCheckInterval;
    AsyncWebServer server; // Declare server as a class member
};
