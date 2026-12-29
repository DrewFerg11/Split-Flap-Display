#pragma once
#include <cstddef>
#include <deque>
#include <map>
#include <set>
#include <string>
using SemaphoreHandle_t = int *;
// Mutexes are tracked so tests can assert work happens while one is held.
inline std::set<SemaphoreHandle_t> fakeMutexes;
inline int fakeMutexesHeld = 0;
inline SemaphoreHandle_t xSemaphoreCreateCounting(int, int count) {
    return new int(count);
}
inline SemaphoreHandle_t xSemaphoreCreateBinary() {
    return new int(0);
}
// Firmware objects own their mutex for the program's lifetime, so the fake keeps them in
// static storage (stable addresses) rather than leaking one per test object.
inline std::deque<int> fakeMutexStorage;
inline SemaphoreHandle_t xSemaphoreCreateMutex() {
    SemaphoreHandle_t mutex = &fakeMutexStorage.emplace_back(1);
    fakeMutexes.insert(mutex);
    return mutex;
}
inline void xSemaphoreGive(SemaphoreHandle_t s) {
    ++*s;
    if (fakeMutexes.count(s)) --fakeMutexesHeld;
}
inline int xSemaphoreTake(SemaphoreHandle_t s, int) {
    if (*s > 0) {
        --*s;
        if (fakeMutexes.count(s)) ++fakeMutexesHeld;
        return 1;
    }
    return 0;
}
inline void vSemaphoreDelete(SemaphoreHandle_t s) {
    if (fakeMutexes.erase(s)) return;
    delete s;
}
inline void vTaskDelete(void *) {}
// Tests set this to make the next N task creations fail (for example, out of memory).
inline int fakeTaskCreateFailures = 0;
inline int fakeTaskCreateCalls = 0;
// The core each named task was last pinned to
inline std::map<std::string, int> fakeTaskCores;
inline int xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, int, void *arg, int, void *, int core) {
    ++fakeTaskCreateCalls;
    fakeTaskCores[name] = core;
    if (fakeTaskCreateFailures > 0) {
        --fakeTaskCreateFailures;
        return 0;
    }
    fn(arg);
    return 1;
}
inline int xPortGetCoreID() {
    return 1;
}
#define pdMS_TO_TICKS(value) (value)
#define pdTRUE 1
#define pdPASS pdTRUE
#define portMAX_DELAY 0xffffffff
