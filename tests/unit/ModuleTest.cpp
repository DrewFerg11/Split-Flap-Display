#include <Preferences.h>
#include <SplitFlapModule.h>
#include <cmath>
#include <gtest/gtest.h>
#include <map>
class ModuleTest : public testing::Test {
  protected:
    TwoWire bus;
    void SetUp() override {
        fakeMillis = 0;
        fakeMicros = 0;
    }
    uint16_t state(size_t index) {
        const auto &bytes = bus.writes.at(index).bytes;
        EXPECT_EQ(bytes.size(), 2u);
        return bytes.at(0) | (bytes.at(1) << 8);
    }
};
TEST_F(ModuleTest, CharacterMappingsUseRealCharsets) {
    for (int count : {37, 48}) {
        SplitFlapModule m(32, 96, 0, 0, count, &bus);
        m.init();
        const char *chars = count == 37 ? SplitFlapModule::StandardChars : SplitFlapModule::ExtendedChars;
        for (int i = 0; i < count; ++i)
            EXPECT_EQ(m.getCharPosition(chars[i]), static_cast<int>(std::floor(i * 96.0 / count)));
        EXPECT_EQ(m.getCharPosition('a'), m.getCharPosition('A'));
        EXPECT_EQ(m.getCharPosition('~'), 0);
    }
}
TEST_F(ModuleTest, StepsWrapPositionAndFollowCoilSequence) {
    SplitFlapModule m(32, 16, 0, 0, 37, &bus);
    m.init();
    bus.writes.clear();
    for (int i = 0; i < 16; ++i) m.step();
    EXPECT_EQ(m.getPosition(), 4);
    const uint16_t expected[] = {0xffe7, 0xfff3, 0xfff9, 0xffed};
    for (int i = 0; i < 16; ++i) EXPECT_EQ(state(i), expected[i % 4]);
}
TEST_F(ModuleTest, StopReleasesCoilsAndStartPreservesLogicalPosition) {
    SplitFlapModule m(32, 96, 0, 0, 37, &bus);
    m.init();
    m.step();
    const int before = m.getPosition();
    bus.writes.clear();
    m.stop();
    ASSERT_EQ(bus.writes.size(), 1u);
    EXPECT_EQ(state(0), 0xffe1);
    EXPECT_EQ(m.getPosition(), before);
    m.start();
    EXPECT_EQ(m.getPosition(), before);
    ASSERT_EQ(bus.writes.size(), 2u);
    EXPECT_EQ(state(1), 0xffe7);
    m.step(); // resumes with the next phase, so the first step of a move really turns the motor (#51)
    EXPECT_EQ(state(2), 0xfff3);
}
TEST_F(ModuleTest, SensorReadsHighBitAndRejectsShortReads) {
    SplitFlapModule m(32, 96, 3, 5, 37, &bus);
    m.init();
    bus.sensorReads = {{0, 0x80}, {0, 0}, {0x80}, {0x80, 0}};
    EXPECT_TRUE(m.readHallEffectSensor());
    EXPECT_FALSE(m.readHallEffectSensor());
    EXPECT_FALSE(m.readHallEffectSensor());
    EXPECT_FALSE(m.readHallEffectSensor());
    m.magnetDetected();
    EXPECT_EQ(m.getPosition(), 8);
}
TEST_F(ModuleTest, BusFailureStopsUsingSensorData) {
    bus.error = 2;
    SplitFlapModule m(32, 96, 0, 0, 37, &bus);
    m.init();
    bus.sensorReads = {{0, 0x80}};
    EXPECT_TRUE(m.getHasErrored());
    EXPECT_FALSE(m.readHallEffectSensor());
}

TEST_F(ModuleTest, CalibrationOffsetsWithinOneRotationAreApplied) {
    for (int offset : {-2, 10}) {
        SplitFlapModule m(32, 96, offset, 5, 37, &bus);
        m.init();
        m.magnetDetected();
        EXPECT_EQ(m.getPosition(), 5 + offset);
    }
}

// A drum turned by a real coil sequence: it only moves when the phase advances, and can be
// made to lose steps. The magnet covers steps 500-579 of 2048.
class DrumTest : public testing::Test {
  protected:
    static constexpr int REV = 2048, MAGNET = 500, WIDTH = 80;
    TwoWire bus;
    int drum = 100, phase = -1, ignoreSteps = 0, coilWrites = 0;
    void SetUp() override {
        fakeMillis = 0;
        fakeMicros = 0;
        bus.onWrite = [this](uint8_t, uint16_t data) {
            const std::map<uint16_t, int> phases = {{0xffe7, 0}, {0xfff3, 1}, {0xfff9, 2}, {0xffed, 3}};
            auto found = phases.find(data);
            if (found == phases.end()) return;
            ++coilWrites;
            int change = phase < 0 ? 0 : (found->second - phase + 4) % 4;
            phase = found->second;
            if (change == 3) change = -1;
            if (change > 0 && ignoreSteps > 0) {
                --ignoreSteps;
                return;
            }
            drum = (drum + change + REV) % REV;
        };
        bus.sensorState = [this](uint8_t) { return drum >= MAGNET && drum < MAGNET + WIDTH; };
    }
    SplitFlapModule makeModule() {
        SplitFlapModule m(32, REV, 0, 730, 37, &bus);
        m.init();
        return m;
    }
    void move(SplitFlapModule &m, int target) {
        m.start();
        m.beginMove(target);
        while (m.isMoving()) m.advance();
        m.stop();
    }
    // Where the drum really is, on the module's scale
    int actual() const { return (drum - MAGNET + 730 + REV) % REV; }
};
TEST_F(DrumTest, HomingFindsTheMagnetThenGoesStraightToTheTarget) {
    auto m = makeModule();
    m.requestHoming();
    move(m, 900);
    EXPECT_NEAR(actual(), 900, 2);
}
TEST_F(DrumTest, HomingFromOnTopOfTheMagnetWaitsForTheNextEdge) {
    drum = MAGNET + 40;
    auto m = makeModule();
    m.requestHoming();
    move(m, 900);
    EXPECT_NEAR(actual(), 900, 2);
}
TEST_F(DrumTest, ManyShortMovesLoseNoSteps) {
    auto m = makeModule();
    m.requestHoming();
    move(m, 800);
    const int before = actual();
    for (int i = 1; i <= 100; ++i) move(m, 800 + i);
    EXPECT_EQ(actual(), before + 100);
    for (int i = 0; i < 100; ++i) move(m, 900); // idle while other modules move
    EXPECT_EQ(actual(), before + 100);
}
TEST_F(DrumTest, WriteCountsAsFailedOnlyAfterThreeAttempts) {
    auto m = makeModule();
    bus.failNextWrites = 2;
    m.start();
    EXPECT_FALSE(m.getHasErrored());
    bus.failNextWrites = 3;
    m.start();
    EXPECT_TRUE(m.getHasErrored());
}
TEST_F(DrumTest, SettlingOntoTheMagnetWhileStoppedIsCorrected) {
    auto m = makeModule();
    m.requestHoming();
    move(m, 720);      // just short of the magnet, at 730
    drum = MAGNET + 1; // released, the drum rolls on to it
    move(m, 800);      // short, so that a missed magnet isn't noticed on the way
    EXPECT_NEAR(actual(), 800, 4);
}
TEST_F(DrumTest, DrumTurnedByHandOntoTheMagnetIsHomedAgain) {
    auto m = makeModule();
    m.requestHoming();
    move(m, 900);
    drum = MAGNET + 10;
    move(m, 1200);
    EXPECT_NEAR(actual(), 1200, 2);
}
TEST_F(DrumTest, LostStepsAreCorrectedAtTheMagnet) {
    auto m = makeModule();
    m.requestHoming();
    move(m, 900);
    ignoreSteps = 30;
    move(m, 850); // most of a turn, past the magnet
    EXPECT_NEAR(actual(), 850, 2);
    EXPECT_NEAR(m.getStats().maxError, 30, 3);
}
TEST_F(DrumTest, StalledDrumIsNoticedAndHomedAgain) {
    auto m = makeModule();
    m.requestHoming();
    move(m, 900);
    ignoreSteps = 400;
    move(m, 850);
    move(m, 1200);
    EXPECT_EQ(m.getStats().missedMagnets, 1u);
    EXPECT_NEAR(actual(), 1200, 2);
}
TEST_F(DrumTest, SearchGivesUpWithoutAMagnet) {
    bus.sensorState = [](uint8_t) { return false; };
    auto m = makeModule();
    m.requestHoming();
    coilWrites = 0;
    move(m, 900);
    EXPECT_LT(coilWrites, REV * 3);
    EXPECT_EQ(m.getPosition(), 900); // still goes to the target, by its own count
    EXPECT_FALSE(m.isHomed());
    EXPECT_EQ(m.getStats().homingFailures, 1u);
}
TEST_F(DrumTest, OneFailedWriteIsRetriedAndTheSensorStaysInUse) {
    auto m = makeModule();
    m.requestHoming();
    bus.failNextWrites = 1;
    move(m, 900);
    EXPECT_FALSE(m.getHasErrored());
    EXPECT_EQ(m.getStats().i2cErrors, 1u);
    bus.failNextWrites = 3; // every attempt of one write
    move(m, 1000);
    move(m, 900);
    EXPECT_FALSE(m.getHasErrored());
    EXPECT_NEAR(actual(), 900, 2);
}
TEST_F(DrumTest, DisabledModuleIsNeverDriven) {
    SplitFlapModule m(32, REV, 0, 730, 37, &bus);
    ModuleCalibration off;
    off.enabled = false;
    m.applyCalibration(off);
    m.init();
    m.requestHoming();
    move(m, 900);
    EXPECT_EQ(coilWrites, 0);
}
TEST_F(DrumTest, MeasuredFlapPositionsAreUsedAndOffsetsStillNudgeThem) {
    ModuleCalibration c;
    c.stepsPerRot = REV;
    c.numChars = 37;
    for (int i = 0; i < 37; ++i) c.flapSteps[i] = static_cast<int16_t>((i * 55 + 1400) % REV);
    ASSERT_EQ(validateModuleCalibration(c), nullptr);
    for (int offset : {0, 10}) {
        SplitFlapModule m(32, REV, offset, 730, 37, &bus);
        m.applyCalibration(c);
        m.init();
        m.requestHoming();
        const int target = m.getCharPosition('B');
        EXPECT_EQ(target, (730 + 1400 + 110) % REV);
        move(m, target);
        EXPECT_NEAR(actual(), target - offset, 2);
    }
}
TEST_F(DrumTest, FlapPositionsForAnotherCharsetAreIgnored) {
    SplitFlapModule m(32, REV, 0, 730, 37, &bus);
    m.init();
    const int evenlySpaced = m.getCharPosition('B');
    ModuleCalibration c;
    c.stepsPerRot = REV;
    c.numChars = 48;
    m.applyCalibration(c);
    EXPECT_EQ(m.getCharPosition('B'), evenlySpaced);
}
TEST(ModuleCalibrationTest, SurvivesStorageAndRejectsNonsense) {
    Preferences::storage.clear();
    ModuleCalibration c, loaded;
    EXPECT_FALSE(loadModuleCalibration(3, loaded));
    c.enabled = false;
    c.stepsPerRot = 2038;
    c.numChars = 48;
    for (int i = 0; i < 48; ++i) c.flapSteps[i] = static_cast<int16_t>(i * 42);
    ASSERT_TRUE(saveModuleCalibration(3, c));
    ASSERT_TRUE(loadModuleCalibration(3, loaded));
    EXPECT_FALSE(loaded.enabled);
    EXPECT_EQ(loaded.stepsPerRot, 2038);
    EXPECT_EQ(loaded.numChars, 48);
    EXPECT_EQ(loaded.flapSteps[47], 47 * 42);
    c.flapSteps[5] = 2038;
    EXPECT_FALSE(saveModuleCalibration(3, c));
    Preferences::storage["calibration"]["m3"] = std::string("1;1;2048;12,garbage");
    EXPECT_FALSE(loadModuleCalibration(3, loaded));
}
