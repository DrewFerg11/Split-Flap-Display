# GENERATE ESP WEB TOOLS MANIFESTS FOR A RELEASE
#
# Produces two manifests as release assets:
#   manifest.json       - full factory flash (bootloader+partitions+otadata+app+littlefs), erases settings
#   manifest-app.json   - in-place update (app+littlefs), preserves settings and calibration
#
# Usage: generate_manifest.py <version> <download-base-url> <out-dir>

import json
import os
import sys

BOARDS_JSON = os.path.join(os.path.dirname(__file__), "..", "boards.json")


def load_boards():
    with open(BOARDS_JSON) as f:
        boards = json.load(f)
    return [b for b in boards if b["released"]]


def asset_name(env, version, kind):
    return "splitflap-%s-%s-%s.bin" % (env, version, kind)


# partitions_4MB.csv's two OTA app slots. The app-only manifest writes the
# same app image to both, since it doesn't know (and ESP Web Tools' static
# manifest format has no way to express) which slot otadata currently marks
# bootable - only the factory image's boot_app0.bin write resets that. A
# single-offset app-only write that lands in the inactive slot succeeds but
# never actually boots, silently leaving the board on its old firmware.
OTA_APP_OFFSETS = [0x10000, 0x190000]

# The display's web pages: the littlefs image, in the partition named "spiffs".
# Settings and calibration are in NVS, which an update doesn't write.
WEB_OFFSET = 0x310000

# (kind of image, offset) for every part a manifest writes
FACTORY_PARTS = [("factory", 0)]
UPDATE_PARTS = [("app", offset) for offset in OTA_APP_OFFSETS] + [("web", WEB_OFFSET)]


def build_manifest(version, download_base_url, parts):
    builds = []
    base = download_base_url.rstrip("/") + "/"
    for board in load_boards():
        builds.append(
            {
                "chipFamily": board["chipFamily"],
                "parts": [
                    {"path": base + asset_name(board["env"], version, kind), "offset": offset}
                    for kind, offset in parts
                ],
            }
        )
    return {
        "name": "Split Flap Display",
        # Release tag (e.g. "v1.2.1"). ESP Web Tools shows this in the flash
        # dialog and compares it against the version Improv reports from the
        # running board, which is what powers the "already on this firmware"
        # detection the Update Firmware Only flow relies on.
        "version": version,
        # After a fresh factory install, ESP Web Tools reboots the board and
        # waits this many seconds for Improv to come up before showing the
        # Wi-Fi setup form. The board needs ~20s to finish booting to homing,
        # so the ESP Web Tools default of 10s is too short and the form gets
        # skipped - bump it to comfortably cover the boot.
        "new_install_improv_wait_time": 30,
        # With no Improv support yet (Step 4), ESP Web Tools can't detect the
        # running firmware, so new_install_prompt_erase=false makes it force a
        # full-chip erase + full write - a clean install with a single confirm
        # dialog. The factory image includes the bootloader, so this is safe.
        # (The app-only manifest is generated for Step 4 but not yet linked from
        # the install page: without Improv it would full-erase then write only
        # the app, leaving no bootloader.)
        "new_install_prompt_erase": False,
        "builds": builds,
    }


def main():
    if len(sys.argv) != 4:
        print("Usage: generate_manifest.py <version> <download-base-url> <out-dir>")
        sys.exit(1)

    version, download_base_url, out_dir = sys.argv[1], sys.argv[2], sys.argv[3]

    factory = build_manifest(version, download_base_url, FACTORY_PARTS)
    app = build_manifest(version, download_base_url, UPDATE_PARTS)

    with open(out_dir + "/manifest.json", "w") as f:
        json.dump(factory, f, indent=2)
    with open(out_dir + "/manifest-app.json", "w") as f:
        json.dump(app, f, indent=2)

    print("Generated manifest.json and manifest-app.json for " + version)


if __name__ == "__main__":
    main()
