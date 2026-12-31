#pragma once

#include "ModuleCalibration.h"

#include <Arduino.h>
#include <Wire.h>

// How well a module is tracking since boot, for calibration and fault finding
struct ModuleStats
{
    int maxError = 0;            // most steps the position was off by at the magnet, homing excluded
    int lastRevolution = 0;      // steps between the last two magnet edges
    uint32_t missedMagnets = 0;  // times the magnet did not show up where expected
    uint32_t homingFailures = 0; // searches that never found the magnet
    uint32_t i2cErrors = 0;      // failed writes, including those a retry fixed
};

class SplitFlapModule {
  public:
    // Constructor declarationS
    SplitFlapModule(); // default constructor required to allocate memory for
    // SplitFlapDisplay class
    SplitFlapModule(
        uint8_t I2Caddress, int stepsPerFullRotation, int stepOffset, int magnetPos, int charSetSize,
        TwoWire *wireBus = &Wire
    );

    void init();
    // Switches off the motor of the module at `address` without setting the module up
    static void releaseCoils(TwoWire *bus, uint8_t address);

    void step(bool updatePosition = true);                   // step motor
    void stop();                                             // write all motor input pins to low
    void start();                                            // re-energize coils to last position, not stepping motor

    int getMagnetPosition() const { return magnetPosition; } // position where magnet is detected
    int getCharPosition(char inputChar);                     // get integer position given single character
    int getPosition() const { return position; }             // get integer position
    int getCharsetSize() const { return numChars; }          // getter for charset size

    bool readHallEffectSensor();                             // return the value read by the hall effect
    // sensor
    void magnetDetected() {
        position = magnetPosition;
    } // update position to magnetposition, called when magnet is detected

    bool getHasErrored() const { return hasErrored; }

    // A move: beginMove() once, then advance() per step while isMoving(). These watch the
    // magnet while turning and correct the position and remaining distance.
    void beginMove(int targetPosition);
    void advance();
    bool isMoving() const { return stepsRemaining > 0; }
    unsigned long getLastStepMicros() const { return lastStepMicros; }
    // The next move finds the magnet first
    void requestHoming() { homingRequired = true; }

    void applyCalibration(const ModuleCalibration &newCalibration);
    const ModuleCalibration &getCalibration() const { return calibration; }
    const ModuleStats &getStats() const { return stats; }
    int getStepsPerRot() const { return stepsPerRot; }
    bool isHomed() const { return homed; }

    static const char StandardChars[37];
    static const char ExtendedChars[48];

  private:
    uint8_t address;                // i2c address of module
    TwoWire *wire;                  // i2c bus this module communicates on
    int position;                   // character drum position
    int stepNumber;                 // current position in the stepping order, to make motor move
    int stepsPerRot;                // number of steps per rotation
    bool hasErrored = false;        // flag to indicate if an error has occurred

    void writeIO(uint16_t data);    // write to motor in pins

    int magnetPosition;             // altered by offsets
    static const int motorPins[];   // Array of motor pins
    static const int HallEffectPIN; // Hall Effect Sensor Pin (On PCF8575)

    const char *chars;              // pointer to active character set
    int charPositions[48];          // support up to 48 characters
    int numChars;                   // current number of characters
    int charSetSize;

    void computeCharPositions();
    // False if the read failed
    bool readSensor(bool &detected);
    void pollMagnet();
    void onMagnetEdge();
    int wrap(int value) const { return ((value % stepsPerRot) + stepsPerRot) % stepsPerRot; }

    ModuleCalibration calibration;
    ModuleStats stats;
    int baseMagnetPosition = 0;  // magnetPosition before this module's offset
    int sharedStepsPerRot = 0;   // stepsPerRot setting, used unless calibrated

    unsigned long lastStepMicros = 0;
    int target = 0;              // where the current move ends
    int stepsRemaining = 0;      // steps left in the current move
    int stepsSinceEdge = 0;      // steps since the magnet was last seen
    int stepsSincePoll = 0;      // steps since the sensor was last read
    int sensorOffSteps = 0;      // how long the sensor has been off; an edge needs a clean run
    bool homingRequired = false; // position unknown: find the magnet before going to target
    bool homed = false;          // position has been set from the magnet
};

// //PINs on the PCF8575 Board
// #define P00  	0
// #define P01  	1
// #define P02  	2
// #define P03  	3
// #define P04  	4
// #define P05  	5
// #define P06  	6
// #define P07  	7
// #define P10  	8
// #define P11  	9
// #define P12  	10
// #define P13  	11
// #define P14  	12
// #define P15  	13
// #define P16  	14
// #define P17  	15
