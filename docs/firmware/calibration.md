---
description: Make every module stop on the right letter, with a webcam or by hand.
---

# Calibration

If modules stop on the wrong letter, or between two letters, calibrate them. There are two ways.

| | Calibration tool | By hand |
| --- | --- | --- |
| What it sets | A stop for every letter | One offset per module, which moves all its letters together |
| You need | A computer with a webcam, and firmware v1.5.0 or later | The display's settings page |
| Best for | Getting every letter right | A module that is off by the same amount on every letter |

A printed drum is never perfectly even. With one offset, some letters can be right while others are still off. The calibration tool measures each one.

## With the calibration tool

[split-flap-calibrator](https://github.com/DrewFerg11/split-flap-calibrator) turns each module, watches the flaps fall through a webcam and saves a stop for every letter. It runs on your computer, for example with Docker, and has its own web page. Follow its [guide for this display](https://github.com/DrewFerg11/split-flap-calibrator/blob/main/docs/split-flap-display.md).

The stops are stored on the display. They stay after a restart, an app-only firmware update and a reset of the settings. A full install erases them.

## By hand

1. Send the display the same letter for every module, for example `AAAAAAAA`.
2. On the settings page, find **Bus 1 Offsets**, and **Bus 2 Offsets** for the second row. The boxes are in the same order as the modules.
3. Change the offset of each module that is wrong. One flap is about 55 steps with 37 characters, or 43 with 48:
    - It shows the letter **after** the right one, such as `B`: **raise** the offset by one flap.
    - It shows the letter **before** the right one: **lower** the offset by one flap. Negative numbers are fine.
4. Save. The display restarts, and you can send the letter again.

To check every letter, use **Accuracy Test** on the display's main page.

**Display Offset**, under the advanced settings, does the same for all modules at once.

Offsets also work after using the calibration tool, for example to nudge one module.

## Switch off a broken module

If a module is broken, switch it off so its motor never turns. On the settings page, press **On** below its offset, so it says **Off**. It works right away, and the display remembers it after a restart. The calibration tool skips modules that are off.

Press it again after the repair, then calibrate the module.

Releases after v1.5.0 have this button. It's part of the display's web page, which **Update Firmware Only** doesn't update.

!!! warning "A full install switches every module on again"
    The display turns all its modules when it first starts. Unplug the motor of a broken module before a full install.
