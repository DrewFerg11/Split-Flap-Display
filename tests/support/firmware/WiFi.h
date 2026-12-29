#pragma once
#include <Arduino.h>
constexpr int WL_IDLE_STATUS = 0, WL_CONNECTED = 3, WL_DISCONNECTED = 6, WIFI_STA = 1;
struct HostIP
{
    String toString() const { return "127.0.0.1"; }
};
struct WiFiFake
{
    bool online = true, ap = false, autoReconnect = false;
    int reconnects = 0, beginCalls = 0, offlineStatus = WL_DISCONNECTED, hotspotUsers = 0;
    int onlineAfterReconnects = 0; // comes online at this retry; 0: never by itself
    unsigned long statusTick = 0;  // every status() call moves the clock on by this much
    int status() {
        fakeMillis += statusTick;
        return online ? WL_CONNECTED : offlineStatus;
    }
    void mode(int) {}
    void begin(const char *, const char *) { ++beginCalls; }
    void disconnect() {}
    void reconnect() {
        if (++reconnects == onlineAfterReconnects) online = true;
    }
    int softAPgetStationNum() { return hotspotUsers; }
    void softAPdisconnect() { ap = false; }
    void setAutoReconnect(bool on) { autoReconnect = on; }
    void persistent(bool) {}
    void setSleep(bool) {}
    void softAP(const char *) { ap = true; }
    HostIP softAPIP() { return {}; }
    HostIP localIP() { return {}; }
};
inline WiFiFake WiFi;
