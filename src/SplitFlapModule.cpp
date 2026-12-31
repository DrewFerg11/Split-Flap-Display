#include "SplitFlapModule.h"

#include "BackgroundTick.h"

// Settle delay that stays Improv-responsive: init()'s delays total 500ms per
// module (~8s for 16 modules), long enough to matter to the web flasher.
static void settleDelay(unsigned long ms) {
    const unsigned long start = millis();
    while (millis() - start < ms) {
        backgroundTick();
        delay(1);
    }
}

// Array of characters, in order, the first item is located on the magnet on the
// character drum
const char SplitFlapModule::StandardChars[37] = {' ', 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L',
                                                 'M', 'N', 'O', 'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y',
                                                 'Z', '0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};

const char SplitFlapModule::ExtendedChars[48] = {
    ' ', 'A', 'B', 'C', 'D', 'E',  'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O',
    'P', 'Q', 'R', 'S', 'T', 'U',  'V', 'W', 'X', 'Y', 'Z', '0', '1', '2', '3', '4',
    '5', '6', '7', '8', '9', '\'', ':', '?', '!', '.', '-', '/', '$', '@', '#', '%',
};

bool hasErrored = false;

// All four coils off, and the sensor pin left as an input. A PCF8575 powers up with every
// pin high instead, which turns all four coils on.
static const uint16_t IDLE_STATE = 0b1111111111100001;

// Sensor polling, in steps. Reads cost bus time, so only read often where an edge matters.
static const int POLL_NEAR = 2;       // homing, or close to where the magnet should be
static const int POLL_FAR = 8;        // elsewhere: enough to notice a drum that slipped
static const int NEAR_MAGNET = 150;   // what counts as close
static const int MIN_OFF_STEPS = 6;   // ignore edges without this much clean "off" before them
static const int MISSED_MAGNET = 110; // this far past the expected edge (~2 flaps), stop trusting position
static const int SETTLE_STEPS = 12;   // furthest a drum may settle across the edge once stopped
static const int WRITE_ATTEMPTS = 3;

// Default Constructor
SplitFlapModule::SplitFlapModule()
    : address(0), wire(&Wire), position(0), stepNumber(0), stepsPerRot(0), chars(StandardChars), numChars(37),
      charSetSize(37) {
    magnetPosition = 710;
}

// Constructor implementation
SplitFlapModule::SplitFlapModule(
    uint8_t I2Caddress, int stepsPerFullRotation, int stepOffset, int magnetPos, int charsetSize, TwoWire *wireBus
)
    : address(I2Caddress), wire(wireBus), position(0), stepNumber(0), stepsPerRot(stepsPerFullRotation),
      charSetSize(charsetSize) {
    magnetPosition = magnetPos + stepOffset;
    baseMagnetPosition = magnetPos;
    sharedStepsPerRot = stepsPerFullRotation;

    chars = (charsetSize == 48) ? ExtendedChars : StandardChars;
    numChars = (charsetSize == 48) ? 48 : 37;
}

void SplitFlapModule::writeIO(uint16_t data) {
    byte error;
    int attempts = 0;
    do {
        wire->beginTransmission(address);
        wire->write(data & 0xFF);        // Send lower byte
        wire->write((data >> 8) & 0xFF); // Send upper byte
        error = wire->endTransmission();
    } while (error > 0 && ++attempts < WRITE_ATTEMPTS);

    stats.i2cErrors += attempts;
    // A glitch must not switch this module's sensor off for good
    if (error == 0) hasErrored = false;
    if (error > 0 && ! hasErrored) {
        hasErrored = true; // Set the error flag
        Serial.print("Error writing data to module ");
        Serial.print(address);
        Serial.print(", error code: ");
        Serial.println(error); // Error codes:
        // 0 = success
        // 1 = data too long to fit in transmit buffer
        // 2 = received NACK on transmit of address
        // 3 = received NACK on transmit of data
        // 4 = other error
    }
}

void SplitFlapModule::computeCharPositions() {
    if (calibration.numChars == numChars) {
        // Measured from the magnet edge. Uses the magnet position without this module's
        // offset, so the offset setting still nudges a calibrated module.
        for (int i = 0; i < numChars; i++) {
            charPositions[i] = wrap(baseMagnetPosition + calibration.flapSteps[i]);
        }
        return;
    }
    float stepSize = (float) stepsPerRot / (float) numChars;
    float currentPosition = 0;
    for (int i = 0; i < numChars; i++) {
        charPositions[i] = (int) currentPosition;
        currentPosition += stepSize;
    }
}

// Takes effect from the next move; must not be called during one.
void SplitFlapModule::applyCalibration(const ModuleCalibration &newCalibration) {
    if (calibration.enabled && ! newCalibration.enabled) stop();
    calibration = newCalibration;
    int newStepsPerRot = calibration.stepsPerRot > 0 ? calibration.stepsPerRot : sharedStepsPerRot;
    if (newStepsPerRot != stepsPerRot) {
        stepsPerRot = newStepsPerRot;
        homingRequired = homingRequired || homed; // the old position was counted on a different scale
        position = wrap(position);
    }
    computeCharPositions();
}

// Init Module, Setup IO Board
void SplitFlapModule::init() {
    computeCharPositions();

    writeIO(IDLE_STATE); // Pin 15 (17) as INPUT, Pins 1-4 as OUTPUT

    stop();              // Write all motor coil inputs LOW

    int initDelay = 100;

    settleDelay(initDelay);
    step();
    settleDelay(initDelay);
    step();
    settleDelay(initDelay);
    step();
    settleDelay(initDelay);
    step();
    settleDelay(initDelay);

    stop();
}

int SplitFlapModule::getCharPosition(char inputChar) {
    inputChar = toupper(inputChar);
    for (int i = 0; i < charSetSize; i++) {
        if (chars[i] == inputChar) {
            return charPositions[i];
        }
    }
    return 0; // Character not found, return blank
}

void SplitFlapModule::stop() {
    writeIO(IDLE_STATE);
}

// One attempt and no error message: this runs before the bus scan, which reports a module
// that doesn't answer.
void SplitFlapModule::releaseCoils(TwoWire *bus, uint8_t address) {
    bus->beginTransmission(address);
    bus->write(IDLE_STATE & 0xFF);
    bus->write((IDLE_STATE >> 8) & 0xFF);
    bus->endTransmission();
}

void SplitFlapModule::start() {
    int nextStep = stepNumber;
    stepNumber = (stepNumber + 3) % 4; // effectively take one off stepNumber
    step(false);                       // write the "previous" step high again, in case turned off
    stepNumber = nextStep;             // or every start would cost a step and drag idle modules back (#51)
}

void SplitFlapModule::step(bool updatePosition) {
    if (! calibration.enabled) return;
    uint16_t stepState;
    switch (stepNumber) {
        case 0:
            stepState = 0b1111111111100111;
            writeIO(stepState);
            break;
        case 1:
            stepState = 0b1111111111110011;
            writeIO(stepState);
            break;
        case 2:
            stepState = 0b1111111111111001;
            writeIO(stepState);
            break;
        case 3:
            stepState = 0b1111111111101101;
            writeIO(stepState);
            break;
    }
    if (updatePosition) {
        position = (position + 1) % stepsPerRot;
        stepNumber = (stepNumber + 1) % 4;
    }
}

void SplitFlapModule::beginMove(int targetPosition) {
    target = targetPosition;

    // The drum can settle across the magnet's edge after stopping just short of it, which
    // no poll sees. Compare with where the last move left the sensor.
    bool detected = false;
    stepsRemaining = 0;
    stepsSincePoll = 0;
    if (! calibration.enabled) return;
    if (readSensor(detected)) {
        if (detected && homed && sensorOffSteps >= MIN_OFF_STEPS) {
            int fromMagnet = wrap(position - magnetPosition);
            if (fromMagnet < SETTLE_STEPS || fromMagnet > stepsPerRot - SETTLE_STEPS) {
                onMagnetEdge();
            } else {
                homingRequired = true; // on the magnet but nowhere near it: turned by hand
            }
        }
        sensorOffSteps = detected ? 0 : MIN_OFF_STEPS;
    }

    // When searching for the magnet the distance isn't known yet: allow a turn and a half,
    // then onMagnetEdge() sets the real distance.
    stepsRemaining = homingRequired ? stepsPerRot + stepsPerRot / 2 : wrap(target - position);
}

void SplitFlapModule::advance() {
    if (stepsRemaining <= 0) return;
    step();
    lastStepMicros = micros(); // after the write: a delayed step must not cut the next one short
    stepsRemaining--;
    stepsSinceEdge++;
    stepsSincePoll++;

    int fromMagnet = wrap(position - magnetPosition);
    bool near = homingRequired || fromMagnet < NEAR_MAGNET || fromMagnet > stepsPerRot - NEAR_MAGNET;
    // Always look on the last step, so an edge can't fall between two moves unseen
    if (stepsRemaining == 0 || stepsSincePoll >= (near ? POLL_NEAR : POLL_FAR)) pollMagnet();

    if (homed && ! homingRequired && stepsSinceEdge > stepsPerRot + MISSED_MAGNET) {
        // The drum is not where we think it is: stalled, slipped or moved by hand
        stats.missedMagnets++;
        homingRequired = true;
        stepsRemaining = stepsPerRot + stepsPerRot / 2;
    } else if (stepsRemaining == 0 && homingRequired) {
        // No magnet in a turn and a half: carry on uncorrected rather than spin forever
        stats.homingFailures++;
        homingRequired = false;
        homed = false;
        stepsRemaining = wrap(target - position);
    }
}

void SplitFlapModule::pollMagnet() {
    int elapsed = stepsSincePoll;
    stepsSincePoll = 0;
    bool detected = false;
    if (! readSensor(detected)) return; // unknown is not "off"

    if (! detected) {
        sensorOffSteps += elapsed;
        return;
    }
    bool isEdge = sensorOffSteps >= MIN_OFF_STEPS;
    sensorOffSteps = 0;
    if (isEdge) onMagnetEdge();
}

void SplitFlapModule::onMagnetEdge() {
    int error = wrap(magnetPosition - position); // + = the drum is further round than we counted
    if (error > stepsPerRot / 2) error -= stepsPerRot;

    if (homed) stats.lastRevolution = stepsSinceEdge;
    if (homed && ! homingRequired && abs(error) > stats.maxError) stats.maxError = abs(error);
    stepsSinceEdge = 0;
    homed = true;
    magnetDetected();

    if (homingRequired) {
        homingRequired = false;
        stepsRemaining = wrap(target - position);
    } else {
        // Already at or just past the target: stop here, don't go round again
        stepsRemaining = (error < stepsRemaining) ? stepsRemaining - error : 0;
    }
}

bool SplitFlapModule::readHallEffectSensor() {
    bool detected = false;
    return readSensor(detected) && detected;
}

bool SplitFlapModule::readSensor(bool &detected) {
    if (hasErrored) {
        return false;
    }

    uint8_t requestBytes = 2;
    wire->requestFrom(address, requestBytes);
    // Make sure the data is available
    if (wire->available() == 2) {
        uint16_t inputState = 0;

        // Read the two bytes and combine them into a 16-bit value
        inputState = wire->read();         // Read the lower byte
        inputState |= (wire->read() << 8); // Read the upper byte and shift it left

        // Bit 15 is the hall effect sensor
        detected = (inputState & (1 << 15)) != 0;
        return true;
    }
    return false;
}
