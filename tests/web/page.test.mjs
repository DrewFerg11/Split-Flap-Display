import test from "node:test";
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import vm from "node:vm";

const source = await readFile(
    new URL("../../src/web/index.js", import.meta.url),
    "utf8",
);
async function page(
    fetchImpl = async () => ({
        json: async () => ({ type: "success", message: "Saved" }),
    }),
) {
    const factories = new Map(),
        requests = [],
        timers = [];
    let initialize;
    const Alpine = {
        data(name, factory) {
            factories.set(name, factory);
        },
        start() {
            initialize();
        },
    };
    const context = vm.createContext({
        window: { location: {} },
        document: {
            addEventListener(name, fn) {
                assert.equal(name, "alpine:init");
                initialize = fn;
            },
        },
        fetch: async (...args) => {
            requests.push(args);
            return fetchImpl(...args);
        },
        setTimeout(fn, delay) {
            timers.push({ fn, delay });
            return timers.length;
        },
        setInterval(fn, delay) {
            timers.push({ fn, delay });
            return timers.length;
        },
        clearInterval() {},
        confirm: () => true,
    });
    const module = new vm.SourceTextModule(source, { context });
    await module.link((name) => {
        assert.equal(name, "alpinejs");
        return new vm.SyntheticModule(
            ["default"],
            function () {
                this.setExport("default", Alpine);
            },
            { context },
        );
    });
    await module.evaluate();
    const model = factories.get("page")("Control");
    Object.assign(model.settings, {
        mode: 6,
        wireAddresses: "32,33,34,35",
        wireOffsets: "0,0,0,0",
    });
    return { model, requests, timers };
}
const settle = () => new Promise(setImmediate);
function payload(request) {
    return JSON.parse(request[1].body);
}

test("module edits keep addresses and offsets aligned", async () => {
    const { model: p } = await page();
    p.addWireModule();
    assert.equal(p.wireCount, 5);
    assert.equal(p.settings.wireOffsets, "0,0,0,0,0");
    p.setWireOffset(1, "-3");
    assert.equal(p.wireOffsetArray[1], "-3");
    p.removeWireModule();
    assert.equal(p.wireCount, 4);
    for (let i = 0; i < 10; i++) p.removeWireModule();
    assert.equal(p.wireCount, 1);
});
for (const multiple of [false, true])
    test(`single bus ${multiple ? "multiple" : "single"} request uses only /text`, async () => {
        const { model: p, requests } = await page();
        p.singleMode = !multiple;
        p.singleWord = "HELLO";
        p.multiWords = ["ONE", "TWO"];
        p.delay = 2;
        p.updateDisplay();
        await settle();
        assert.equal(requests.length, 1);
        assert.equal(requests[0][0], "/text");
        assert.equal(
            payload(requests[0]).mode,
            multiple ? "multiple" : "single",
        );
        assert.deepEqual(
            payload(requests[0]).words,
            multiple ? ["ONE", "TWO"] : ["HELLO"],
        );
    });
for (const multiple of [false, true])
    test(`dual row ${multiple ? "multiple" : "single"} request preserves rows`, async () => {
        const { model: p, requests } = await page();
        p.settings.wire1Addresses = "32,33";
        p.separateRows = true;
        p.singleMode = !multiple;
        p.row1 = "TOP";
        p.row2 = "BOTTOM";
        p.multiWords = ["TOP", "BOTTOM"];
        p.updateDisplay();
        await settle();
        const body = payload(requests[0]);
        assert.equal(body.mode, multiple ? "dual-multiple" : "dual-single");
        if (!multiple) {
            assert.equal(body.row1, "TOP");
            assert.equal(body.row2, "BOTTOM");
        }
        assert.equal(p.isWordOverLimit("ABC", 1), true);
        assert.equal(p.isWordOverLimit("ABC", 0), false);
    });
test("the second row can be removed and added again", async () => {
    const { model: p, requests } = await page();
    p.settings.wire1Addresses = "32";
    p.settings.wire1Offsets = "5";
    p.removeWire1Module();
    assert.equal(p.settings.wire1Addresses, "");
    assert.equal(p.settings.wire1Offsets, "");
    assert.equal(p.wire1Count, 0);
    assert.equal(p.hasSecondRow, false);
    assert.equal(p.isDualI2C, true); // the settings page still offers it

    p.separateRows = true;
    p.singleMode = true;
    p.singleWord = "HELLO";
    p.updateDisplay();
    await settle();
    assert.equal(payload(requests[0]).mode, "single");

    p.addWire1Module();
    assert.equal(p.settings.wire1Addresses, "32");
    assert.equal(p.settings.wire1Offsets, "0");
    assert.equal(p.hasSecondRow, true);
});
test("a negative offset can be typed for a module in the second row", async () => {
    const { model: p } = await page();
    for (const [addresses, offsets, typed] of [
        ["32,33,34", "0,0,0", "0,-5,0"],
        ["32", "0", "-5"],
    ]) {
        p.settings.wire1Addresses = addresses;
        p.settings.wire1Offsets = offsets;
        const index = p.wire1Count > 1 ? 1 : 0;
        p.setWire1Offset(index, ""); // what the browser gives for just "-"
        assert.equal(p.wire1OffsetArray.length, p.wire1Count);
        p.setWire1Offset(index, "-5");
        assert.equal(p.settings.wire1Offsets, typed);
    }
});
test("a module is switched on the display, counting both rows", async () => {
    let reply = { type: "success" };
    const { model: p, requests } = await page(async (url, options) => ({
        json: async () =>
            url === "/calibration" && !options
                ? {
                      modules: [0, 1, 2, 3, 4, 5].map((index) => ({
                          index,
                          enabled: index !== 1,
                          flaps: [],
                      })),
                  }
                : reply,
    }));
    p.settings.wire1Addresses = "32,33";
    p.settings.wire1Offsets = "0,0";
    await p.loadModules();
    assert.equal(p.moduleAt(1, 1).enabled, false);
    assert.equal(p.moduleAt(2, 1).index, 5);

    await p.toggleModule(p.moduleAt(2, 1));
    assert.equal(requests.at(-1)[0], "/calibration");
    assert.deepEqual(payload(requests.at(-1)), {
        modules: [{ index: 5, enabled: false }],
    });
    assert.equal(p.moduleAt(2, 1).enabled, false);

    reply = { type: "error", message: "Busy" };
    await p.toggleModule(p.moduleAt(2, 1));
    assert.equal(p.moduleAt(2, 1).enabled, false);
    assert.equal(p.dialog.type, "error");
    assert.equal(p.switching, false);

    // The numbers no longer match the display's until it restarts
    p.removeWireModule();
    assert.equal(p.moduleAt(2, 1), undefined);
    p.addWire1Module();
    assert.equal(p.moduleAt(2, 1), undefined);
});
test("saved passwords stay unless they are changed or removed", async () => {
    const { model: p, requests } = await page(async () => ({
        json: async () => ({
            type: "success",
            name: "Hall",
            savedPasswords: ["password", "mqtt_pass"],
        }),
    }));
    const saved = async () => {
        p.save();
        await settle();
        return payload(requests.at(-1));
    };
    await p.loadSettings();
    assert.equal(p.settings.savedPasswords, undefined);
    assert.match(p.passwordHint("password", "none"), /Saved/);
    assert.equal(p.passwordHint("otaPass", "none"), "none");
    assert.equal("password" in (await saved()), false);

    p.settings.password = ""; // typed something and deleted it again
    assert.equal("password" in (await saved()), false);
    p.settings.password = "new";
    p.settings.otaPass = "first";
    assert.equal((await saved()).password, "new");
    assert.equal(p.settings.password, "");
    assert.match(p.passwordHint("otaPass", "none"), /Saved/);
    assert.equal("otaPass" in (await saved()), false);

    p.removePassword("mqtt_pass");
    assert.equal((await saved()).mqtt_pass, "");
});
function lockedDisplay(password) {
    const sent = [];
    const fetchImpl = async (path, { headers }) => {
        const entered = headers["X-Admin-Password"];
        sent.push([path, entered]);
        const ok = entered === password;
        return {
            status: ok ? 200 : 401,
            json: async () => ({
                type: ok ? "success" : "error",
                message: ok ? "Done" : "Admin password required",
            }),
        };
    };
    return { sent, fetchImpl };
}
test("a change asks for the admin password once", async () => {
    const { sent, fetchImpl } = lockedDisplay("s3cret");
    const { model: p } = await page(fetchImpl);
    p.singleWord = "HELLO";
    p.updateDisplay();
    await settle();
    assert.equal(p.unlock.show, true);
    assert.equal(p.unlock.wrong, false);
    assert.equal(p.dialog.show, false);

    p.closeUnlock("grün"); // can't be sent, so it isn't tried
    assert.equal(p.unlock.wrong, true);
    p.closeUnlock("wrong");
    await settle();
    assert.equal(p.unlock.show, true);
    assert.equal(p.unlock.wrong, true);
    p.closeUnlock("s3cret");
    await settle();
    assert.equal(p.unlock.show, false);
    assert.equal(p.dialog.message, "Done");
    assert.deepEqual(sent, [
        ["/text", undefined],
        ["/text", "wrong"],
        ["/text", "s3cret"],
    ]);

    p.settings.mode = 2;
    p.updateDisplay();
    await settle();
    assert.equal(p.unlock.show, false);
    assert.equal(p.dialog.type, "success");
    assert.deepEqual(sent.at(-1), ["/settings", "s3cret"]);
});
test("both pages show the one password dialog", async () => {
    const { model: p } = await page();
    assert.match(p.unlockDialog, /id="unlockPassword"/);
    assert.match(p.unlockText, /needs its admin password/);
    p.unlock.wrong = true;
    assert.match(p.unlockText, /isn't right/);
    for (const name of ["index.html", "settings.html"]) {
        const html = await readFile(
            new URL(`../../src/web/${name}`, import.meta.url),
            "utf8",
        );
        assert.equal(html.match(/x-html="unlockDialog"/g)?.length, 1, name);
        assert.doesNotMatch(html, /unlockPassword/, name);
    }
});
test("cancelling the admin password changes nothing and says why", async () => {
    const { sent, fetchImpl } = lockedDisplay("s3cret");
    const { model: p } = await page(fetchImpl);
    p.save();
    await settle();
    assert.equal(p.saving, true);
    p.closeUnlock("wrong");
    await settle();
    p.closeUnlock(null);
    await settle();
    assert.equal(p.unlock.show, false);
    assert.equal(p.saving, false);
    assert.equal(p.dialog.type, "error");
    assert.match(p.dialog.message, /Admin password/);

    p.save(); // starts again, without the wrong one
    await settle();
    assert.equal(p.unlock.wrong, false);
    assert.deepEqual(sent, [
        ["/settings", undefined],
        ["/settings", "wrong"],
        ["/settings", undefined],
    ]);
});
test("a new admin password is used right away, and forgotten when removed", async () => {
    const { model: p, requests } = await page();
    p.settings.adminPass = "first";
    p.save();
    await settle();
    assert.equal(payload(requests.at(-1)).adminPass, "first");
    assert.equal(p.settings.adminPass, "");

    p.removePassword("adminPass");
    p.save();
    await settle();
    assert.equal(requests.at(-1)[1].headers["X-Admin-Password"], "first");
    assert.equal(payload(requests.at(-1)).adminPass, "");
    p.save();
    await settle();
    assert.equal("X-Admin-Password" in requests.at(-1)[1].headers, false);
});
test("the offset help gives the size of a flap for the character set", async () => {
    const { model: p } = await page();
    p.settings.stepsPerRot = 2048;
    for (const [charset, flap] of [
        [37, 55],
        [48, 43],
    ]) {
        let help;
        p.$dispatch = (event, detail) => (help = { event, ...detail });
        p.settings.charset = charset;
        p.showOffsetHelp();
        assert.equal(help.event, "open-help");
        assert.match(help.content, new RegExp(`add ${flap}\\.`));
    }
});
test("invalid input is rejected before fetch", async () => {
    const { model: p, requests } = await page();
    p.singleWord = "   ";
    p.updateDisplay();
    assert.equal(p.dialog.type, "error");
    p.singleMode = false;
    p.multiWords = [];
    p.updateDisplay();
    p.multiWords = ["A"];
    p.delay = 0;
    p.updateDisplay();
    assert.equal(requests.length, 0);
});
test("accuracy mode posts its own command and starts its timer", async () => {
    const { model: p, requests, timers } = await page();
    p.settings.mode = 9;
    p.accuracyDelay = 2;
    p.accuracyStepSize = 3;
    p.updateDisplay();
    await settle();
    assert.equal(requests.length, 1);
    assert.equal(requests[0][0], "/text");
    assert.deepEqual(payload(requests[0]), {
        mode: "accuracy",
        delay: 2,
        stepSize: 3,
    });
    assert.ok(timers.some((t) => t.delay === 2000));
    p.stopAccuracyTest();
    assert.equal(p.accuracyInterval, null);
});
test("date mode saves mode without issuing a competing text command", async () => {
    const { model: p, requests } = await page();
    p.settings.mode = 2;
    p.updateDisplay();
    await settle();
    assert.equal(requests.length, 1);
    assert.equal(requests[0][0], "/settings");
    assert.deepEqual(payload(requests[0]), { mode: 2 });
});
test("failed settings load clears loading and reports an error", async () => {
    const { model: p } = await page(async () => {
        throw new Error("offline");
    });
    p.loadSettings();
    await settle();
    assert.equal(p.loading.settings, false);
    assert.equal(p.dialog.type, "error");
});
test("save reports validation errors and releases saving state", async () => {
    const { model: p } = await page(async () => ({
        json: async () => ({
            type: "error",
            message: "Bad pin",
            errors: { key: "sdaPin", message: "Conflict" },
        }),
    }));
    p.save();
    assert.equal(p.saving, true);
    await settle();
    assert.equal(p.saving, false);
    assert.equal(p.errors.key, "sdaPin");
    assert.equal(p.errors.message, "Conflict");
    assert.equal(p.dialog.type, "error");
});
test("network failure posting text is visible", async () => {
    const { model: p } = await page(async () => {
        throw new Error("offline");
    });
    p.singleWord = "HI";
    p.updateDisplay();
    await settle();
    assert.equal(p.dialog.message, "offline");
    assert.equal(p.dialog.type, "error");
});
