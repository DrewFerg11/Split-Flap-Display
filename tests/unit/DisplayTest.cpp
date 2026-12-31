#include "Configuration.h"

#include <SplitFlapDisplay.h>
#include <SplitFlapMqtt.h>
#include <gtest/gtest.h>
#include <map>
#include <vector>
extern int backgroundCalls;
class DisplayTest : public testing::Test {
  protected:
    JsonSettings settings = configuration();
    void SetUp() override {
        Preferences::storage.clear();
        Wire = TwoWire{};
        Wire1 = TwoWire{};
        fakeMillis = 0;
        fakeMicros = 0;
        backgroundCalls = 0;
    }
};
TEST_F(DisplayTest, CentersTruncatesAndClearsWithPublishedDisplayState) {
    SplitFlapDisplay display(settings);
    SplitFlapMqtt mqtt;
    display.init();
    display.setMqtt(&mqtt);
    const int width = display.getNumModules();
    display.writeString("ABC", 15, true);
    EXPECT_EQ(mqtt.state.size(), static_cast<size_t>(width));
    EXPECT_EQ(mqtt.state.find("ABC"), static_cast<size_t>((width - 3) / 2));
    display.writeString("ABCDEFGHIJKLMNO", 15, false);
    EXPECT_EQ(mqtt.state, std::string("ABCDEFGHIJKLMNO").substr(0, width));
    display.writeString("", 15, false);
    EXPECT_EQ(mqtt.state, std::string(width, ' '));
}

TEST_F(DisplayTest, BackgroundCallbackRunsDuringMotion) {
    TwoWire bus;
    SplitFlapModule module(32, 16, 0, 0, 37, &bus);
    module.init();
    backgroundCalls = 0;
    int target = 10;
    SplitFlapDisplay::moveModules(&module, 1, &target, 15, true, 16, 15, [] { ++backgroundCalls; });
    EXPECT_EQ(module.getPosition(), target);
    EXPECT_GT(backgroundCalls, 0);
}
TEST_F(DisplayTest, ZeroModuleMoveDoesNothing) {
    const auto before = Wire.writes.size();
    SplitFlapDisplay::moveModules(nullptr, 0, nullptr, 15, true, 96, 15);
    EXPECT_EQ(Wire.writes.size(), before);
}
TEST_F(DisplayTest, MotionClampsTargetsWrapsAndReleasesCoils) {
    TwoWire bus;
    SplitFlapModule module(32, 16, 0, 0, 37, &bus);
    module.init();
    int target = 99;
    SplitFlapDisplay::moveModules(&module, 1, &target, 15, true, 16, 15);
    EXPECT_EQ(module.getPosition(), 15);
    EXPECT_EQ(target, 15);
    target = -1;
    SplitFlapDisplay::moveModules(&module, 1, &target, 15, true, 16, 15);
    EXPECT_EQ(module.getPosition(), 0);
    EXPECT_EQ(target, 0);
    ASSERT_FALSE(bus.writes.empty());
    EXPECT_EQ(bus.writes.back().bytes, (std::vector<uint8_t>{0xe1, 0xff}));
}
// Values an older version could have saved. Each stopped the display from starting, so the
// settings page could not be reached to correct them.
TEST_F(DisplayTest, StartsWithSavedMotionSettingsThatCannotBeUsed) {
    Preferences::storage["test-config"]["stepsPerRot"] = 0;
    Preferences::storage["test-config"]["maxVel"] = 0.0f;
    Preferences::storage["test-config"]["charset"] = 99;
    SplitFlapDisplay display(settings);
    display.init();
    EXPECT_EQ(display.getCharsetSize(), 37);
    EXPECT_EQ(display.getModule(0).getStepsPerRot(), 2048);
    display.writeString("AB", 15, false);
    EXPECT_EQ(display.getModule(1).getPosition(), display.getModule(1).getStepsPerRot() * 2 / 37);
    EXPECT_EQ(display.getMoveCount(), 1u);
}
TEST_F(DisplayTest, StoredCalibrationIsLoadedAtStartup) {
    ModuleCalibration stored;
    stored.enabled = false;
    stored.stepsPerRot = 2040;
    ASSERT_TRUE(saveModuleCalibration(1, stored));
    SplitFlapDisplay display(settings);
    display.init();
    EXPECT_TRUE(display.getModule(0).getCalibration().enabled);
    EXPECT_FALSE(display.getModule(1).getCalibration().enabled);
    EXPECT_EQ(display.getModule(1).getStepsPerRot(), 2040);
}
TEST_F(DisplayTest, ReleaseFlagPreservesEnergizedCoils) {
    TwoWire bus;
    SplitFlapModule module(32, 16, 0, 0, 37, &bus);
    module.init();
    int target = 7;
    SplitFlapDisplay::moveModules(&module, 1, &target, 15, false, 16, 15);
    EXPECT_EQ(module.getPosition(), 7);
    EXPECT_NE(bus.writes.back().bytes, (std::vector<uint8_t>{0xe1, 0xff}));
}
// Motors slip when two steps come too close together, which used to happen after a delayed write
TEST_F(DisplayTest, DelayedWritesNeverShortenTheNextStep) {
    TwoWire bus;
    std::map<uint8_t, std::vector<uint64_t>> stepTimes;
    int writes = 0;
    bus.onWrite = [&](uint8_t address, uint16_t) {
        fakeMicros += ++writes % 5 == 0 ? 40000 : 100; // now and then the bus is held up
        stepTimes[address].push_back(fakeMicros);
    };
    SplitFlapModule modules[2] = {{32, 2048, 0, 0, 37, &bus}, {33, 2048, 0, 0, 37, &bus}};
    for (auto &module : modules) module.init();
    stepTimes.clear();
    int targets[2] = {200, 150};
    // Slow, so that a step takes far longer than the fake clock's 1 ms per reading
    SplitFlapDisplay::moveModules(modules, 2, targets, 2, true, 2048, 15);
    const double timePerStep = 60e6 / 2 / 2048;
    for (auto &[address, times] : stepTimes) {
        ASSERT_GT(times.size(), 100u);
        for (size_t i = 1; i < times.size(); ++i) EXPECT_GE(times[i] - times[i - 1], timePerStep) << "step " << i;
    }
}
#ifdef ENABLE_DUAL_I2C
TEST_F(DisplayTest, BothBusesStepAwayFromWifiAndWire1StaysOnItsOwnCore) {
    fakeTaskCores.clear();
    SplitFlapDisplay display(settings);
    display.init();
    ASSERT_EQ(fakeTaskCores.size(), 1u);
    const int wire1Core = fakeTaskCores.begin()->second;
    display.writeStringDual("A", "BCDE", 15, true);
    EXPECT_EQ(fakeTaskCores.at("bus1Move"), 1);
    EXPECT_EQ(fakeTaskCores.at("bus2Move"), 1);
    EXPECT_EQ(fakeTaskCores.at("bus2Move"), wire1Core); // or transfers can be lost (#89)
}
TEST_F(DisplayTest, RowsUseIndependentWidthsAndBuses) {
    SplitFlapDisplay display(settings);
    SplitFlapMqtt mqtt;
    display.init();
    display.setMqtt(&mqtt);
    Wire.writes.clear();
    Wire1.writes.clear();
    display.writeStringDual("A", "BCDE", 15, true);
    EXPECT_EQ(mqtt.state, " A  |BCD");
    EXPECT_FALSE(Wire.writes.empty());
    EXPECT_FALSE(Wire1.writes.empty());
    for (const auto &w : Wire.writes) EXPECT_GE(w.address, 32);
    for (const auto &w : Wire1.writes) EXPECT_LE(w.address, 34);
}
TEST_F(DisplayTest, UsesOneRowWhenNoSecondRowIsFoundOrSaved) {
    Wire1.error = 2; // nothing answers
    SplitFlapDisplay display(settings);
    display.init();
    EXPECT_EQ(display.getWire1Count(), 0);
    EXPECT_EQ(display.getNumModules(), 4);
    EXPECT_EQ(settings.getString("wire1Addresses"), ""); // what the settings page shows
    EXPECT_EQ(settings.getString("wire1Offsets"), "");
    EXPECT_FALSE(settings.isSaved("wire1Addresses"));    // looks again at the next start
}
TEST_F(DisplayTest, KeepsTheSecondRowWhenOneModuleAnswers) {
    Wire1.failNextWrites = 2;                            // only the last of the three answers
    SplitFlapDisplay display(settings);
    display.init();
    EXPECT_EQ(display.getWire1Count(), 3);
}
TEST_F(DisplayTest, KeepsASavedSecondRowThatDoesNotAnswer) {
    settings.putString("wire1Addresses", "32,33");
    settings.putString("wire1Offsets", "0,0");
    Wire1.error = 2;
    SplitFlapDisplay display(settings);
    display.init();
    EXPECT_EQ(display.getWire1Count(), 2);
}
TEST_F(DisplayTest, LooksForASecondRowAgainAfterAReset) {
    settings.putString("wire1Addresses", ""); // saved as one row
    settings.putString("wire1Offsets", "");
    ASSERT_TRUE(settings.reset());
    Wire1.error = 2;
    SplitFlapDisplay display(settings);
    display.init();
    EXPECT_EQ(display.getWire1Count(), 0);
}
TEST_F(DisplayTest, Wire1InitRetriesWithASmallerStack) {
    fakeTaskCreateFailures = 1;
    fakeTaskCreateCalls = 0;
    SplitFlapDisplay display(settings);
    display.init();
    EXPECT_EQ(fakeTaskCreateCalls, 2);
    EXPECT_EQ(Wire1.begins, 1);
}
TEST_F(DisplayTest, Wire1InitFallsBackWhenItsTaskCannotStart) {
    fakeTaskCreateFailures = 2;
    fakeTaskCreateCalls = 0;
    SplitFlapDisplay display(settings);
    display.init();
    EXPECT_EQ(fakeTaskCreateCalls, 2);
    EXPECT_EQ(fakeTaskCreateFailures, 0);
    EXPECT_EQ(Wire1.begins, 1);
    Wire1.writes.clear();
    display.writeStringDual("A", "BCDE", 15, true);
    EXPECT_FALSE(Wire1.writes.empty());
}
#endif
