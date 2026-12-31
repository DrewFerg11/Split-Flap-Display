#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <map>
#include <memory>
constexpr int HTTP_GET = 1, HTTP_POST = 2, HTTP_HEAD = 32;
struct AsyncWebHeader
{
    String text;
    const String &value() const { return text; }
};
class AsyncWebServerRequest {
  public:
    int verb = HTTP_POST, status = 0;
    String path, body;
    std::map<std::string, AsyncWebHeader> headers;
    const AsyncWebHeader *getHeader(const char *name) const {
        auto found = headers.find(name);
        return found == headers.end() ? nullptr : &found->second;
    }
    int method() const { return verb; }
    const char *methodToString() const { return verb == HTTP_POST ? "POST" : "GET"; }
    String url() const { return path; }
    String hostName = "clock.local";
    const String &host() const { return hostName; }
    void send(int code, const char * = "", String text = "") {
        status = code;
        body = text;
    }
    void redirect(const char *) { status = 302; }
};
using ArMiddlewareNext = std::function<void()>;
struct AsyncCallbackJsonWebHandler
{
    String path;
    std::function<void(AsyncWebServerRequest *, JsonVariant &)> callback;
    AsyncCallbackJsonWebHandler(const char *p, std::function<void(AsyncWebServerRequest *, JsonVariant &)> fn)
        : path(p), callback(fn) {}
};
class AsyncWebServer {
  public:
    inline static AsyncWebServer *active = nullptr;
    explicit AsyncWebServer(int) { active = this; }
    std::vector<std::unique_ptr<AsyncCallbackJsonWebHandler>> jsonHandlers;
    std::map<std::pair<std::string, int>, std::function<void(AsyncWebServerRequest *)>> routes;
    void on(const char *path, int method, std::function<void(AsyncWebServerRequest *)> fn) {
        routes[{path, method}] = fn;
    }
    void onNotFound(std::function<void(AsyncWebServerRequest *)>) {}
    void addHandler(AsyncCallbackJsonWebHandler *handler) { jsonHandlers.emplace_back(handler); }
    std::function<void(AsyncWebServerRequest *, ArMiddlewareNext)> middleware;
    void addMiddleware(std::function<void(AsyncWebServerRequest *, ArMiddlewareNext)> fn) { middleware = fn; }
    template <typename... Args> void serveStatic(Args...) {}
    void begin() {}
    std::map<std::string, AsyncWebHeader> browserHeaders; // sent with every request, e.g. Origin
    String hostName = "clock.local";
    AsyncWebServerRequest
    request(const char *path, const char *payload, int method = HTTP_POST, const char *adminPassword = nullptr) {
        AsyncWebServerRequest req;
        req.path = path;
        req.verb = method;
        req.headers = browserHeaders;
        req.hostName = hostName;
        if (adminPassword) req.headers["X-Admin-Password"] = {adminPassword};
        auto handle = [&] { this->handle(req, path, payload, method); };
        middleware ? middleware(&req, handle) : handle();
        return req;
    }
    void handle(AsyncWebServerRequest &req, const char *path, const char *payload, int method) {
        if (routes.count({path, method})) return routes.at({path, method})(&req);
        JsonDocument doc;
        deserializeJson(doc, payload);
        JsonVariant json = doc.as<JsonVariant>();
        for (auto &h : jsonHandlers)
            if (h->path == String(path)) {
                return h->callback(&req, json);
            }
        req.status = 404;
    }
};
