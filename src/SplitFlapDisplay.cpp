#include "SplitFlapDisplay.h"

#include "BackgroundTick.h"
#include "JsonSettings.h"
#include "SplitFlapModule.h"
#include "SplitFlapMqtt.h"

#include <freertos/semphr.h>

SplitFlapDisplay::SplitFlapDisplay(JsonSettings &settings) : settings(settings) {}

#ifdef ENABLE_DUAL_I2C
// Core that drives Wire1: bus2Move in moveToDual() is pinned here. Wire1.begin()
// installs the ESP-IDF I2C driver, which binds the bus's interrupt to the calling
// core, so it must run on this core too. With the ISR on the other core, the
// driver's completion path (post DONE, then set the bus idle) can interleave with
// the next transfer and drop it: a 1 s timeout, error code 5, and a lost step (#89).
// To move Wire1 to another core, change this constant, never bus2Move's argument alone;
// any later Wire1.end()/begin() (a re-init) must run on this core too, or #89 returns.
// Not core 0: Wi-Fi runs there and delays steps, which makes motors slip. Both buses share
// core 1; they mostly wait on I2C, and moveModules() yields between steps.
static const int WIRE1_CORE = 1;

struct Wire1Init
{
    int sda;
    int scl;
    bool ok;
    SemaphoreHandle_t done;
};

static void wire1InitTask(void *param) {
    Wire1Init *init = static_cast<Wire1Init *>(param);
    init->ok = Wire1.begin(init->sda, init->scl);
    Wire1.setClock(400000);
    xSemaphoreGive(init->done);
    vTaskDelete(NULL);
}

// Runs Wire1.begin() on WIRE1_CORE and waits for it, so its ISR shares that core.
static bool beginWire1OnItsCore(int sda, int scl) {
    Wire1Init init = {sda, scl, false, xSemaphoreCreateBinary()};
    // begin()/setClock() need little stack, so retry smaller if memory is short.
    for (int stack : {3072, 2048}) {
        if (init.done &&
            xTaskCreatePinnedToCore(wire1InitTask, "wire1Init", stack, &init, 2, NULL, WIRE1_CORE) == pdPASS) {
            xSemaphoreTake(init.done, portMAX_DELAY);
            vSemaphoreDelete(init.done);
            return init.ok;
        }
    }
    // No task (out of memory): begin here rather than wait forever. The bus works, but its
    // ISR is on this core while bus2Move runs on WIRE1_CORE, so #89's write timeouts can
    // return. One timeout latches that module's error flag, which stops its hall-sensor
    // feedback, and a step dropped during homing shifts its reference for later moves.
    if (init.done) vSemaphoreDelete(init.done);
    Serial.printf(
        "[WARN] Wire1 init task failed; began on core %d, not %d: write timeouts possible (#89)\n",
        (int) xPortGetCoreID(),
        WIRE1_CORE
    );
    bool ok = Wire1.begin(sda, scl);
    Wire1.setClock(400000);
    return ok;
}
#endif

void SplitFlapDisplay::loadBusSettings() {
    // Wire (Bus 1)
    std::vector<int> wAddrs = settings.getIntVector("wireAddresses");
    std::vector<int> wOffsets = settings.getIntVector("wireOffsets");
    wireCount = wAddrs.size();
    for (int i = 0; i < wireCount; i++) {
        wireAddresses[i] = (uint8_t) wAddrs[i];
        wireOffsets[i] = wOffsets[i];
    }
    SDAPin = settings.getInt("sdaPin");
    SCLPin = settings.getInt("sclPin");

#ifdef ENABLE_DUAL_I2C
    // Wire1 (Bus 2)
    std::vector<int> w1Addrs = settings.getIntVector("wire1Addresses");
    std::vector<int> w1Offsets = settings.getIntVector("wire1Offsets");
    wire1Count = w1Addrs.size();
    for (int i = 0; i < wire1Count; i++) {
        wire1Addresses[i] = (uint8_t) w1Addrs[i];
        wire1Offsets[i] = w1Offsets[i];
    }
    SDA2Pin = settings.getInt("sda2Pin");
    SCL2Pin = settings.getInt("scl2Pin");
#else
    wire1Count = 0;
#endif

    numModules = wireCount + wire1Count;
}

// releaseCoils() needs the buses before init() runs. Starting one twice is not an option for
// Wire1: it has to be started on its own core (see WIRE1_CORE).
void SplitFlapDisplay::beginBuses() {
    if (busesStarted) return;
    busesStarted = true;

    Wire.begin(SDAPin, SCLPin);
    Wire.setClock(400000);

#ifdef ENABLE_DUAL_I2C
    wire1Ok = beginWire1OnItsCore(SDA2Pin, SCL2Pin);
    if (! wire1Ok) {
        Serial.printf("[ERROR] Wire1.begin() failed (SDA=%d, SCL=%d)\n", SDA2Pin, SCL2Pin);
    }
#endif
}

// A PCF8575 powers up with every pin high, which turns on all four coils of its motor. Until
// something writes to it, every motor draws its full current: enough to pull the 5 V supply
// down on a large display (#52). backgroundTick() between writes because a bus with nothing
// on it makes each write wait for its timeout, and the web flasher is waiting for an answer.
void SplitFlapDisplay::releaseCoils() {
    loadBusSettings();
    beginBuses();
    for (int i = 0; i < wireCount; i++) {
        SplitFlapModule::releaseCoils(&Wire, wireAddresses[i]);
        backgroundTick();
    }
#ifdef ENABLE_DUAL_I2C
    for (int i = 0; wire1Ok && i < wire1Count; i++) {
        SplitFlapModule::releaseCoils(&Wire1, wire1Addresses[i]);
        backgroundTick();
    }
#endif
}

void SplitFlapDisplay::init() {
    stepsPerRot = settings.getInt("stepsPerRot");
    displayOffset = settings.getInt("displayOffset");
    magnetPosition = settings.getInt("magnetPosition");
    maxVel = settings.getFloat("maxVel");
    charSetSize = settings.getInt("charset");

    loadBusSettings();
    beginBuses();

#ifdef ENABLE_DUAL_I2C
    // This build can drive two rows, but the display may have only one. Once a second row
    // is saved, trust the setting: its cable may just be loose.
    if (wire1Ok && ! settings.isSaved("wire1Addresses") && ! anyWire1ModuleAnswers()) {
        Serial.println("No second row found: using one row");
        settings.setDefault("wire1Addresses", "");
        settings.setDefault("wire1Offsets", "");
        wire1Count = 0;
        numModules = wireCount;
    }
#endif

    // Wire modules fill indices 0..(wireCount-1)
    for (int i = 0; i < wireCount; i++) {
        modules[i] = SplitFlapModule(
            wireAddresses[i], stepsPerRot, wireOffsets[i] + displayOffset, magnetPosition, charSetSize, &Wire
        );
    }

#ifdef ENABLE_DUAL_I2C
    // Wire1 modules fill indices wireCount..(numModules-1)
    for (int i = 0; i < wire1Count; i++) {
        modules[wireCount + i] = SplitFlapModule(
            wire1Addresses[i], stepsPerRot, wire1Offsets[i] + displayOffset, magnetPosition, charSetSize, &Wire1
        );
    }
#endif

    configI2cModules();
    scanI2cModules();

    for (int i = 0; i < numModules; i++) {
        ModuleCalibration calibration;
        if (loadModuleCalibration(i, calibration)) {
            modules[i].applyCalibration(calibration);
            Serial.printf("Module %d: %s\n", i, calibration.enabled ? "calibrated" : "DISABLED");
            if (calibration.numChars != 0 && calibration.numChars != modules[i].getCharsetSize()) {
                Serial.printf(
                    "[WARN] Module %d: ignoring its %d flap positions, the charset has %d\n",
                    i,
                    calibration.numChars,
                    modules[i].getCharsetSize()
                );
            }
        }
        modules[i].init();
    }
}

#ifdef ENABLE_DUAL_I2C
bool SplitFlapDisplay::anyWire1ModuleAnswers() {
    for (int i = 0; i < wire1Count; i++) {
        Wire1.beginTransmission(wire1Addresses[i]);
        if (Wire1.endTransmission() == 0) return true;
    }
    return false;
}
#endif

void SplitFlapDisplay::configI2cModules() {
    Serial.println("\n=== I2C Configuration ===");

    Serial.printf("%-6s (SDA=%d, SCL=%d): ", "Wire", SDAPin, SCLPin);
    for (int i = 0; i < wireCount; i++) {
        Serial.printf("[%d]0x%02X ", i, wireAddresses[i]);
    }
    if (wireCount == 0) Serial.print("(none)");
    Serial.println();

#ifdef ENABLE_DUAL_I2C
    Serial.printf("%-6s (SDA=%d, SCL=%d): ", "Wire1", SDA2Pin, SCL2Pin);
    for (int i = 0; i < wire1Count; i++) {
        Serial.printf("[%d]0x%02X ", wireCount + i, wire1Addresses[i]);
    }
    if (wire1Count == 0) Serial.print("(none)");
    Serial.println();
#endif

    Serial.printf("Total modules: %d\n", numModules);
    Serial.println("=========================");
}

void SplitFlapDisplay::scanI2cModules() {
    Serial.println("\n=== I2C Scanner ===");

    struct BusCfg
    {
        TwoWire *bus;
        const char *name;
        uint8_t *addrs;
        int count;
        int idxOffset;
    };

    BusCfg buses[] = {
        {&Wire, "Wire", wireAddresses, wireCount, 0},
#ifdef ENABLE_DUAL_I2C
        {&Wire1, "Wire1", wire1Addresses, wire1Count, wireCount},
#endif
    };
    int numBuses = sizeof(buses) / sizeof(buses[0]);

    for (int b = 0; b < numBuses; b++) {
        TwoWire *bus = buses[b].bus;
        const char *busName = buses[b].name;
        uint8_t *cfgAddrs = buses[b].addrs;
        int cfgCount = buses[b].count;
        int idxOff = buses[b].idxOffset;

        // Full address range scan so we can see unexpected devices and diagnose
        // buses that appear dead vs modules at wrong addresses
        bool cfgFound[MAX_MODULES] = {};
        bool anyFound = false;

        Serial.printf("%-6s:", busName);

        for (uint8_t addr = 1; addr < 127; addr++) {
            bus->beginTransmission(addr);
            uint8_t err = bus->endTransmission();
            if (err != 0) continue;

            anyFound = true;

            // Match against configured addresses
            int modIdx = -1;
            for (int i = 0; i < cfgCount; i++) {
                if (cfgAddrs[i] == addr) {
                    modIdx = idxOff + i;
                    cfgFound[i] = true;
                    break;
                }
            }

            if (modIdx >= 0) {
                Serial.printf(" [%d]0x%02X", modIdx, addr);
            } else {
                Serial.printf(" 0x%02X(unexpected)", addr);
            }
        }

        if (! anyFound) Serial.print(" (none found)");
        Serial.println();

        // Report any configured modules that did not respond
        for (int i = 0; i < cfgCount; i++) {
            if (! cfgFound[i]) {
                Serial.printf("  -> [%d]0x%02X MISSING\n", idxOff + i, cfgAddrs[i]);
            }
        }
    }

    Serial.println("===================\n");
}

void SplitFlapDisplay::testAll() {
    char testChars[37] = {' ', 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O', 'P', 'Q', 'R',
                          'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z', '0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
    int numChars = sizeof(testChars) / sizeof(testChars[0]);
    int targetPositions[numModules];

    int charPos;
    for (int i = 0; i < numChars; i++) {
        // Serial.print("Target Positions: [");
        // fill array with same char

        for (int j = 0; j < numModules; j++) {
            targetPositions[j] = modules[j].getCharPosition(testChars[i]);
            // Serial.print(targetPositions[j]);
            // Serial.print(" , ");
        }
        // Serial.println("]");

        moveTo(targetPositions);
        delay(500);
    }
}

void SplitFlapDisplay::testRandom(float speed) {
    char testChars[37] = {' ', 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O', 'P', 'Q', 'R',
                          'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z', '0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};

    int targetPositions[numModules];
    char randChar;

    Serial.print("Target: ");
    for (int i = 0; i < numModules; i++) {
        randChar = testChars[random(0, 37)];
        targetPositions[i] = modules[i].getCharPosition(randChar);
        Serial.print(randChar);
    }
    Serial.println(" ");
    moveTo(targetPositions, speed);
}

void SplitFlapDisplay::testCount() {
    int count = 0;
    int maxCount = pow(10, numModules);
    char targetChar;
    int targetInteger;

    int targetPositions[numModules];

    for (int i = 0; i < maxCount; i++) {
        // get each character in the count integer
        for (int j = 0; j < numModules; j++) {
            targetInteger = (i % (int) pow(10, j + 1)) / (int) pow(10, j);
            targetChar = targetInteger + '0'; // convert to char
            targetPositions[numModules - j - 1] = modules[j].getCharPosition(targetChar);
        }

        moveTo(targetPositions);
        delay(250);
    }
}

// The next move turns each module to its magnet, then straight on to its character.
void SplitFlapDisplay::requestHomingAll() {
    Serial.println("Homing");
    for (int i = 0; i < numModules; i++) {
        modules[i].requestHoming();
    }
}

void SplitFlapDisplay::home(float speed) {
    homeToChar(' ', speed);
}

void SplitFlapDisplay::homeToString(String homeString, float speed, bool centering) {
    requestHomingAll();
    writeString(homeString, speed, centering);
}

void SplitFlapDisplay::homeToChar(char homeChar, float speed) {
    requestHomingAll();
    writeChar(homeChar, speed);
}

void SplitFlapDisplay::writeChar(char inputChar, float speed) {
    int targetPositions[numModules];
    // Iterate through the input string and process each character
    for (int i = 0; i < numModules; i++) {
        targetPositions[i] = modules[i].getCharPosition(inputChar);
    }
    moveTo(targetPositions, speed);
}

void SplitFlapDisplay::writeString(String inputString, float speed, bool centering) {
    String displayString = inputString.substring(0, numModules);

    if (centering) {
        int totalPadding = numModules - displayString.length();
        int paddingLeft = totalPadding / 2;
        int paddingRight = totalPadding - paddingLeft;

        // Add padding to the left
        String result = "";
        for (int i = 0; i < paddingLeft; i++) {
            result += " ";
        }

        // Add the original string
        result += displayString;

        // Add padding to the right
        for (int i = 0; i < paddingRight; i++) {
            result += " ";
        }
        displayString = result;
    } else {                                          // pad blanks to end, if no centering
        while (displayString.length() < numModules) { // Pad with spaces
            displayString += " ";                     // Padding with space
        }
    }

    int targetPositions[numModules];
    // Iterate through the input string and process each character
    for (int i = 0; i < displayString.length(); i++) {
        char currentChar = displayString[i];
        // Serial.println(currentChar);
        targetPositions[i] = modules[i].getCharPosition(currentChar);
    }
    moveTo(targetPositions, speed);

    if (mqtt && mqtt->isConnected()) {
        mqtt->publishState(displayString);
    }
}

void SplitFlapDisplay::moveTo(int targetPositions[], float speed, bool releaseMotors) {
#ifdef ENABLE_DUAL_I2C
    if (wire1Count > 0) {
        moveToDual(targetPositions, speed, releaseMotors);
        return;
    }
#endif
    // Main thread, so servicing Improv during the move is safe.
    moveModules(modules, numModules, targetPositions, speed, releaseMotors, stepsPerRot, maxVel, backgroundTick);
    moveCount++;
}

void SplitFlapDisplay::moveModules(
    SplitFlapModule *mods, int count, int *targets, float speed, bool releaseMotors, int stepsPerRot, float maxVel,
    void (*idleCallback)()
) {
    if (count == 0) return;

    speed = constrain(speed, 2.0f, maxVel);
    float stepsPerSecond = (speed / 60.0f) * stepsPerRot;
    float timePerStep = 1000000.0f / stepsPerSecond;

    int startStopDelay = 200; // time to wait to let motor realign itself to
    // magnetic field on stop and start

    // Re-energize coils and give the motor time to align to magnetic field
    startMotors(mods, count);
    delay(startStopDelay);

    for (int i = 0; i < count; i++) {
        targets[i] = constrain(
            targets[i],
            0,
            mods[i].getStepsPerRot() - 1
        ); // Constrain to avoid errors with incorrect inputs
        mods[i].beginMove(targets[i]);
    }

    unsigned long lastIdleTime = micros();
    bool isFinished = false;

    while (! isFinished) {
        isFinished = true;
        for (int i = 0; i < count; i++) {
            if (! mods[i].isMoving()) continue;
            isFinished = false;
            // micros() per module: the ones before it may have spent a while on the bus
            if ((micros() - mods[i].getLastStepMicros()) > timePerStep) {
                mods[i].advance(); // one step; also watches the magnet
            }
        }

        if ((micros() - lastIdleTime) > 20 * 1000) {
            // Service Improv on this ~20ms cadence, keeping the
            // microsecond-timed stepping path free of extra work. A param
            // rather than a direct call so busMovementTask can pass nullptr
            // (Improv's parser isn't thread-safe).
            if (idleCallback) idleCallback();
            lastIdleTime = micros();
        }
        yield(); // let the other bus's task step on time
    }
    if (releaseMotors) {
        delay(startStopDelay);
        stopMotors(mods, count);
    }
}

void SplitFlapDisplay::startMotors(SplitFlapModule *mods, int count) {
    for (int i = 0; i < count; i++) {
        mods[i].start();
    }
}

void SplitFlapDisplay::stopMotors(SplitFlapModule *mods, int count) {
    for (int i = 0; i < count; i++) {
        mods[i].stop();
    }
}

bool SplitFlapDisplay::requestCalibration(const CalibrationRequest &request) {
    if (calibrationPending) return false;
    calibrationRequest = request;
    calibrationPending = true; // last: hands calibrationRequest over to the main loop
    return true;
}

void SplitFlapDisplay::serviceCalibration() {
    if (! calibrationPending) return;
    int targets[MAX_MODULES] = {0};

    switch (calibrationRequest.action) {
        case CalibrationAction::Home:
            requestHomingAll();
            for (int i = 0; i < numModules; i++) targets[i] = modules[i].getMagnetPosition();
            moveTo(targets, calibrationRequest.speed);
            break;
        case CalibrationAction::Jog:
            for (int i = 0; i < numModules; i++) {
                targets[i] = (modules[i].getPosition() + calibrationRequest.steps[i]) % modules[i].getStepsPerRot();
            }
            moveTo(targets, calibrationRequest.speed);
            break;
        case CalibrationAction::Apply:
            for (int i = 0; i < numModules; i++) {
                if (! calibrationRequest.hasCalibration[i]) continue;
                modules[i].applyCalibration(calibrationRequest.calibrations[i]);
                if (! saveModuleCalibration(i, calibrationRequest.calibrations[i])) {
                    Serial.printf("[ERROR] Could not store calibration for module %d\n", i);
                }
            }
            break;
    }

    calibrationCount++;
    calibrationPending = false;
}

void SplitFlapDisplay::setMqtt(SplitFlapMqtt *mqttHandler) {
    mqtt = mqttHandler;
}

// =============================================================================
// Dual I2C bus support — all code below only compiled when ENABLE_DUAL_I2C is
// defined (WROOM build). The two buses drive physically separate rows of
// modules and run their movement loops on independent FreeRTOS tasks.
// =============================================================================
#ifdef ENABLE_DUAL_I2C

struct BusMoveParams
{
    SplitFlapModule *modules;
    int count;
    int *targets;
    float speed;
    bool releaseMotors;
    int stepsPerRot;
    float maxVel;
    SemaphoreHandle_t doneSem;
};

static void busMovementTask(void *param) {
    BusMoveParams *p = static_cast<BusMoveParams *>(param);
    // No idleCallback: background task, and Improv's parser isn't thread-safe.
    // moveToDual()'s wait loop services Improv from the main thread instead.
    SplitFlapDisplay::moveModules(
        p->modules, p->count, p->targets, p->speed, p->releaseMotors, p->stepsPerRot, p->maxVel
    );
    xSemaphoreGive(p->doneSem);
    vTaskDelete(NULL);
}

void SplitFlapDisplay::moveToDual(int *targetPositions, float speed, bool releaseMotors) {
    int tasksToWait = 0;
    SemaphoreHandle_t doneSem = xSemaphoreCreateCounting(2, 0);

    BusMoveParams wireParams = {
        modules, wireCount, targetPositions, speed, releaseMotors, stepsPerRot, maxVel, doneSem
    };
    BusMoveParams wire1Params = {
        modules + wireCount, wire1Count, targetPositions + wireCount, speed, releaseMotors, stepsPerRot, maxVel, doneSem
    };

    if (wireCount > 0) {
        xTaskCreatePinnedToCore(busMovementTask, "bus1Move", 4096, &wireParams, 1, NULL, 1);
        tasksToWait++;
    }
    if (wire1Count > 0) {
        // Must stay WIRE1_CORE, where Wire1's interrupt was installed (#89): change the
        // constant, never this argument alone.
        xTaskCreatePinnedToCore(busMovementTask, "bus2Move", 4096, &wire1Params, 1, NULL, WIRE1_CORE);
        tasksToWait++;
    }

    // Short-timeout poll so Improv stays serviced while the bus tasks step.
    for (int i = 0; i < tasksToWait; i++) {
        while (xSemaphoreTake(doneSem, pdMS_TO_TICKS(20)) != pdTRUE) {
            backgroundTick();
        }
    }

    vSemaphoreDelete(doneSem);
    moveCount++;
}

void SplitFlapDisplay::homeToStringDual(String row1, String row2, float speed, bool centering) {
    requestHomingAll();
    writeStringDual(row1, row2, speed, centering);
}

void SplitFlapDisplay::writeStringDual(String row1, String row2, float speed, bool centering) {
    int targetPositions[numModules];

    // Process row 1 (Wire bus — top row)
    String displayRow1 = row1.substring(0, wireCount);
    if (centering) {
        int padding = wireCount - displayRow1.length();
        int padLeft = padding / 2;
        String padded = "";
        for (int i = 0; i < padLeft; i++) padded += " ";
        padded += displayRow1;
        while ((int) padded.length() < wireCount) padded += " ";
        displayRow1 = padded;
    } else {
        while ((int) displayRow1.length() < wireCount) displayRow1 += " ";
    }
    for (int i = 0; i < wireCount; i++) {
        targetPositions[i] = modules[i].getCharPosition(displayRow1[i]);
    }

    // Process row 2 (Wire1 bus — bottom row)
    String displayRow2 = row2.substring(0, wire1Count);
    if (centering) {
        int padding = wire1Count - displayRow2.length();
        int padLeft = padding / 2;
        String padded = "";
        for (int i = 0; i < padLeft; i++) padded += " ";
        padded += displayRow2;
        while ((int) padded.length() < wire1Count) padded += " ";
        displayRow2 = padded;
    } else {
        while ((int) displayRow2.length() < wire1Count) displayRow2 += " ";
    }
    for (int i = 0; i < wire1Count; i++) {
        targetPositions[wireCount + i] = modules[wireCount + i].getCharPosition(displayRow2[i]);
    }

    moveToDual(targetPositions, speed, true);

    if (mqtt && mqtt->isConnected()) {
        mqtt->publishState(displayRow1 + "|" + displayRow2);
    }
}

#endif // ENABLE_DUAL_I2C
