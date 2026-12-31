import Alpine from "alpinejs";
window.Alpine = Alpine;

const PASSWORDS = ["password", "mqtt_pass", "otaPass", "adminPass"];

let adminPassword = ""; // only until the page is closed: a browser would store it unencrypted

// Asks for the admin password when the display wants it. Both pages show it with x-html.
const UNLOCK_DIALOG = `
    <div
        x-show="unlock.show"
        x-cloak
        @keydown.escape.window="unlock.show && closeUnlock(null)"
        class="fixed inset-0 z-50 flex items-center justify-center p-4 backdrop-blur bg-black/50"
    >
        <form
            class="bg-neutral-800 text-white rounded-lg shadow-lg p-6 max-w-md w-full"
            role="dialog"
            aria-modal="true"
            aria-labelledby="unlockTitle"
            @submit.prevent="closeUnlock(unlock.password)"
        >
            <label
                id="unlockTitle"
                for="unlockPassword"
                class="block text-xl font-bold"
                >Admin password</label
            >
            <p
                class="mt-2 text-sm"
                x-text="unlockText"
                :class="{'text-red-400': unlock.wrong}"
            ></p>
            <input
                class="w-full p-3 mt-4 text-lg border border-gray-600 rounded-md text-center bg-neutral-700 text-gray-100"
                type="password"
                id="unlockPassword"
                autocomplete="current-password"
                x-model="unlock.password"
                x-effect="unlock.show && setTimeout(() => $el.focus(), 50)"
            />
            <div class="flex gap-2 mt-4">
                <button
                    type="button"
                    class="grow p-3 text-lg font-semibold rounded-md bg-neutral-600 hover:bg-neutral-500"
                    @click="closeUnlock(null)"
                >
                    Cancel
                </button>
                <button
                    type="submit"
                    class="grow p-3 text-lg font-semibold rounded-md bg-green-600 hover:bg-green-500"
                >
                    OK
                </button>
            </div>
        </form>
    </div>
`;

document.addEventListener("alpine:init", () => {
    Alpine.data("page", (type) => ({
        get header() {
            return this.settings.name || "Split Flap";
        },

        loading: {
            settings: true,
            timezones: true,
        },
        firmwareVersion: "",
        saving: false,
        dialog: {
            show: false,
            message: "",
            type: null,
        },
        settings: {
            mode: 2,
            dateFormat: "{dd}-{mm}-{yy}",
            timeFormat: "{HH}:{MM}",
        },
        unlock: { show: false, password: "", wrong: false, done: null },
        unlockDialog: UNLOCK_DIALOG,
        get unlockText() {
            return this.unlock.wrong
                ? "That password isn't right. Try again."
                : "This display needs its admin password for changes.";
        },
        errors: {},
        savedPasswords: [], // names only: the display doesn't send the passwords
        timezones: {},
        modules: [], // from the display: { index, enabled }, first row first
        firstRowCount: 0, // how many of those are in the first row
        switching: false,

        // Control page specific
        singleMode: true,
        singleWord: "",
        row1: "",
        row2: "",
        multiWord: "",
        multiWords: [],
        delay: 1,
        centerText: false,
        separateRows: false,
        accuracyDelay: 5,
        accuracyStepSize: 1,
        accuracyStep: 0,
        accuracyInterval: null,

        get processing() {
            return (
                this.saving || this.loading.settings || this.loading.timezones
            );
        },

        get isDualI2C() {
            return this.settings.wire1Addresses !== undefined;
        },
        get hasSecondRow() {
            return this.wire1Count > 0;
        },

        // Bus 1 (Wire)
        get wireAddressArray() {
            return (
                this.settings.wireAddresses?.split(",").map((s) => s.trim()) ||
                []
            );
        },
        setWireAddress(index, value) {
            const arr = this.wireAddressArray;
            arr[index] = value;
            this.settings.wireAddresses = arr.join(",");
        },
        get wireOffsetArray() {
            return (
                this.settings.wireOffsets?.split(",").map((s) => s.trim()) || []
            );
        },
        setWireOffset(index, value) {
            const arr = this.wireOffsetArray;
            arr[index] = value;
            this.settings.wireOffsets = arr.join(",");
        },
        get wireCount() {
            return this.wireAddressArray.length;
        },
        addWireModule() {
            const addr = (32 + this.wireCount).toString();
            this.settings.wireAddresses = [...this.wireAddressArray, addr].join(
                ",",
            );
            this.settings.wireOffsets = [...this.wireOffsetArray, "0"].join(
                ",",
            );
        },
        removeWireModule() {
            if (this.wireCount > 1) {
                this.settings.wireAddresses = this.wireAddressArray
                    .slice(0, -1)
                    .join(",");
                this.settings.wireOffsets = this.wireOffsetArray
                    .slice(0, -1)
                    .join(",");
            }
        },

        // Bus 2 (Wire1)
        get wire1AddressArray() {
            if (!this.settings.wire1Addresses) return []; // no second row
            return this.settings.wire1Addresses.split(",").map((s) => s.trim());
        },
        setWire1Address(index, value) {
            const arr = this.wire1AddressArray;
            arr[index] = value;
            this.settings.wire1Addresses = arr.join(",");
        },
        get wire1OffsetArray() {
            if (!this.hasSecondRow) return [];
            // Keep empty ones: a box is empty while someone types the minus sign
            return (this.settings.wire1Offsets ?? "")
                .split(",")
                .map((s) => s.trim());
        },
        setWire1Offset(index, value) {
            const arr = this.wire1OffsetArray;
            arr[index] = value;
            this.settings.wire1Offsets = arr.join(",");
        },
        showOffsetHelp() {
            const { stepsPerRot, charset } = this.settings;
            const flap = Math.round(stepsPerRot / charset);
            this.$dispatch("open-help", {
                title: "Offsets",
                content: `
                    <p>An offset moves all letters of one module together. The boxes are in the same order as the modules.</p>
                    <ul class="list-disc list-inside mt-3">
                        <li>One flap is about <strong>${flap}</strong> steps.</li>
                        <li>It shows the letter <strong>after</strong> the right one: add ${flap}.</li>
                        <li>It shows the letter <strong>before</strong> the right one: subtract ${flap}.</li>
                    </ul>
                    <p class="mt-3">Saving a change restarts the display.</p>
                    <p class="mt-3"><strong>On / Off:</strong> switch a broken module off so its motor never turns. This works right away, without saving.</p>
                    <p class="mt-3">For the best result, use the calibration tool with a webcam. It sets every letter for you.</p>
                    <a href="https://drewferg11.github.io/Split-Flap-Display/firmware/calibration/" target="_blank" rel="noopener"
                        class="block w-full mt-4 p-3 text-center font-semibold rounded-md bg-green-600 hover:bg-green-500 text-white">Open the calibration guide</a>`,
            });
        },
        get wire1Count() {
            return this.wire1AddressArray.length;
        },
        addWire1Module() {
            const addr = (32 + this.wire1Count).toString();
            // Offsets first: without a second row there are none
            this.settings.wire1Offsets = [...this.wire1OffsetArray, "0"].join(
                ",",
            );
            this.settings.wire1Addresses = [
                ...this.wire1AddressArray,
                addr,
            ].join(",");
        },
        removeWire1Module() {
            if (this.wire1Count > 0) {
                this.settings.wire1Addresses = this.wire1AddressArray
                    .slice(0, -1)
                    .join(",");
                this.settings.wire1Offsets = this.wire1OffsetArray
                    .slice(0, -1)
                    .join(",");
            }
        },

        get accuracyCharSet() {
            const std = [
                " ",
                "A",
                "B",
                "C",
                "D",
                "E",
                "F",
                "G",
                "H",
                "I",
                "J",
                "K",
                "L",
                "M",
                "N",
                "O",
                "P",
                "Q",
                "R",
                "S",
                "T",
                "U",
                "V",
                "W",
                "X",
                "Y",
                "Z",
                "0",
                "1",
                "2",
                "3",
                "4",
                "5",
                "6",
                "7",
                "8",
                "9",
            ];
            if (this.settings.charset === 48) {
                return [
                    ...std,
                    "'",
                    ":",
                    "?",
                    "!",
                    ".",
                    "-",
                    "/",
                    "$",
                    "@",
                    "#",
                    "%",
                ];
            }
            return std;
        },
        get accuracyCharIndex() {
            const len = this.accuracyCharSet.length;
            return (this.accuracyStep * this.accuracyStepSize) % len;
        },
        get accuracyLoopCount() {
            const len = this.accuracyCharSet.length;
            return Math.floor(
                (this.accuracyStep * this.accuracyStepSize) / len,
            );
        },
        get accuracyCurrentChar() {
            return this.accuracyCharSet[this.accuracyCharIndex] ?? "";
        },

        startAccuracyTest() {
            if (this.accuracyDelay < 1) {
                return this.showDialog(
                    "Delay must be at least 1 second.",
                    "error",
                );
            }
            this.stopAccuracyTest();
            this.accuracyStep = 0;
            this.post("/text", {
                mode: "accuracy",
                delay: this.accuracyDelay,
                stepSize: this.accuracyStepSize,
            })
                .then((res) => res.json())
                .then((res) => {
                    if (res.type === "success") {
                        this.accuracyInterval = setInterval(() => {
                            this.accuracyStep++;
                        }, this.accuracyDelay * 1000);
                    }
                    this.showDialog(res.message, res.type);
                })
                .catch((err) => this.showDialog(err.message, "error"));
        },

        stopAccuracyTest() {
            if (this.accuracyInterval !== null) {
                clearInterval(this.accuracyInterval);
                this.accuracyInterval = null;
            }
        },

        get maxCharsHint() {
            if (this.hasSecondRow && this.separateRows) {
                return `max ${this.wireCount} / ${this.wire1Count} chars (Row 1 / Row 2)`;
            }
            return `max ${this.wireCount + (this.isDualI2C ? this.wire1Count : 0)} chars`;
        },

        isWordOverLimit(word, index) {
            if (this.hasSecondRow && this.separateRows) {
                const limit =
                    index % 2 === 0 ? this.wireCount : this.wire1Count;
                return word.length > limit;
            }
            return (
                word.length >
                this.wireCount + (this.isDualI2C ? this.wire1Count : 0)
            );
        },

        init() {
            const settingsLoaded = this.loadSettings();
            this.loadVersion();
            if (type === "Settings") {
                this.loadTimezones();
                settingsLoaded.then(() => this.loadModules());
            }
        },

        // Every change goes through here: it asks for the admin password if needed
        async post(path, body) {
            for (;;) {
                const headers = { "Content-Type": "application/json" };
                if (adminPassword) headers["X-Admin-Password"] = adminPassword;
                const res = await fetch(path, {
                    method: "POST",
                    headers,
                    body: JSON.stringify(body),
                });
                if (res.status !== 401) return res;
                const wrong = adminPassword !== "";
                adminPassword = "";
                const entered = await this.askAdminPassword(wrong);
                if (entered === null) return res; // cancelled
                adminPassword = entered;
            }
        },

        // The password, or null if cancelled
        askAdminPassword(wrong) {
            this.unlock.done?.(null);
            return new Promise((resolve) => {
                this.unlock = {
                    show: true,
                    password: "",
                    wrong,
                    done: resolve,
                };
            });
        },
        closeUnlock(password) {
            // The display accepts no other characters, and the browser can't send them
            if (password !== null && !/^[!-~]+$/.test(password)) {
                this.unlock.wrong = true;
                return;
            }
            const { done } = this.unlock;
            this.unlock = {
                show: false,
                password: "",
                wrong: false,
                done: null,
            };
            done?.(password);
        },

        loadVersion() {
            fetch("/version")
                .then((res) => res.json())
                .then((data) => {
                    this.firmwareVersion = data.version;
                })
                .catch(() => {});
        },

        loadSettings() {
            return fetch("/settings")
                .then((res) => res.json())
                .then(({ savedPasswords = [], ...data }) => {
                    this.savedPasswords = savedPasswords;
                    savedPasswords.forEach((key) => delete this.settings[key]);
                    Object.assign(this.settings, data);
                    this.separateRows = this.hasSecondRow;
                })
                .catch(() =>
                    this.showDialog("Failed to load settings", "error", true),
                )
                .finally(() => {
                    this.loading.settings = false;
                });
        },

        loadModules() {
            this.firstRowCount = this.wireCount;
            return fetch("/calibration")
                .then((res) => res.json())
                .then((data) => {
                    this.modules = data.modules.map(({ index, enabled }) => ({
                        index,
                        enabled,
                    }));
                })
                .catch(() => {}); // the page works without the switches
        },

        // The module behind an offset box. None while the boxes don't match the
        // modules the display is running with, such as after adding one.
        moduleAt(row, i) {
            if (
                this.wireCount !== this.firstRowCount ||
                this.wireCount + this.wire1Count !== this.modules.length
            ) {
                return undefined;
            }
            return this.modules[row === 1 ? i : this.firstRowCount + i];
        },

        toggleModule(module) {
            if (this.switching) return;
            this.switching = true;
            const enabled = !module.enabled;
            const name = `Module ${module.index + 1}`;
            return this.post("/calibration", {
                modules: [{ index: module.index, enabled }],
            })
                .then((res) => res.json())
                .then((data) => {
                    if (data.type !== "success") throw new Error(data.message);
                    module.enabled = enabled;
                    this.showDialog(`${name} is ${enabled ? "on" : "off"}.`);
                })
                .catch(() =>
                    this.showDialog(
                        `Could not switch ${name}. Try again.`,
                        "error",
                    ),
                )
                .finally(() => (this.switching = false));
        },

        passwordHint(key, hint) {
            return this.savedPasswords.includes(key)
                ? "Saved. Type to change"
                : hint;
        },

        // Takes effect with the next save, which then sends an empty password
        removePassword(key) {
            this.savedPasswords = this.savedPasswords.filter((k) => k !== key);
            this.settings[key] = "";
        },

        loadTimezones() {
            fetch("/timezones.json")
                .then((res) => res.json())
                .then((data) => {
                    this.timezones = data;
                })
                .catch(() =>
                    this.showDialog(
                        "Failed to load timezones. Refresh the page.",
                        "error",
                        true,
                    ),
                )
                .finally(() => (this.loading.timezones = false));
        },

        updateDisplay() {
            const dualSeparate = this.hasSecondRow && this.separateRows;

            if (this.settings.mode === 6) {
                if (!this.singleMode && this.delay < 1) {
                    return this.showDialog(
                        "Delay must be at least 1 second.",
                        "error",
                    );
                }
                if (
                    this.singleMode &&
                    !dualSeparate &&
                    this.singleWord.trim() === ""
                ) {
                    return this.showDialog(
                        "Single word cannot be empty.",
                        "error",
                    );
                }
                if (!this.singleMode && this.multiWords.length === 0) {
                    return this.showDialog(
                        "Word list cannot be empty.",
                        "error",
                    );
                }
            }

            // Modes 6 and 9 use /text which calls setMode() internally.
            // Sending mode 6/9 to /settings races with /text setting the real
            // firmware mode (0/1/7/8/9) and can cause the loop to hit
            // default:break, silently dropping the update.
            if (this.settings.mode === 9) {
                this.startAccuracyTest();
                return;
            }

            if (this.settings.mode === 6) {
                let body;
                if (dualSeparate && this.singleMode) {
                    body = {
                        mode: "dual-single",
                        row1: this.row1,
                        row2: this.row2,
                        center: this.centerText,
                    };
                } else if (dualSeparate && !this.singleMode) {
                    body = {
                        mode: "dual-multiple",
                        words: this.multiWords,
                        delay: this.delay,
                        center: this.centerText,
                    };
                } else {
                    body = {
                        mode: this.singleMode ? "single" : "multiple",
                        words: this.singleMode
                            ? [this.singleWord]
                            : this.multiWords,
                        delay: this.delay,
                        center: this.centerText,
                    };
                }
                this.post("/text", body)
                    .then((res) => res.json())
                    .then((res) => this.showDialog(res.message, res.type))
                    .catch((err) => this.showDialog(err.message, "error"));
            } else {
                // Date / Time / Random — /settings is the only update needed
                this.post("/settings", { mode: this.settings.mode })
                    .then((res) => res.json())
                    .then((res) =>
                        this.showDialog(
                            res.type === "success"
                                ? "Mode updated successfully."
                                : res.message,
                            res.type,
                        ),
                    )
                    .catch((err) => this.showDialog(err.message, "error"));
            }
        },

        addWord() {
            if (this.multiWord.trim() !== "") {
                this.multiWords.push(this.multiWord.trim());
            }
            this.multiWord = "";
        },

        removeWord(index) {
            this.multiWords.splice(index, 1);
        },

        save() {
            this.saving = true;
            this.errors = {};

            // An empty box keeps the saved password
            const changes = { ...this.settings };
            this.savedPasswords.forEach((key) => {
                if (!changes[key]) delete changes[key];
            });

            this.post("/settings", changes)
                .then((res) => res.json())
                .then((data) => {
                    this.errors = data.errors || {};
                    if (data.type === "success") {
                        if (changes.adminPass !== undefined) {
                            adminPassword = changes.adminPass;
                        }
                        PASSWORDS.forEach((key) => {
                            if (!changes[key]) return;
                            this.removePassword(key);
                            this.savedPasswords.push(key);
                        });
                    }
                    this.showDialog(data.message, data.type, data.persistent);
                    if (data.redirect) {
                        setTimeout(() => {
                            window.location.href = data.redirect;
                        }, 10000);
                    }
                })
                .catch(() =>
                    this.showDialog("Failed to save settings.", "error"),
                )
                .finally(() => (this.saving = false));
        },

        reset() {
            if (
                confirm("Are you sure you want to reset settings to defaults?")
            ) {
                this.post("/settings/reset")
                    .then((res) => res.json())
                    .then((data) => {
                        this.showDialog(
                            data.message,
                            data.type,
                            data.persistent,
                        );
                        if (data.type !== "error") adminPassword = "";
                        this.loadSettings();
                    })
                    .catch(() => {
                        this.showDialog("Failed to reset settings.", "error");
                    });
            }
        },

        showDialog(message, type = "success", persistent = false) {
            this.dialog.message = message;
            this.dialog.type = type;
            this.dialog.show = true;

            if (!persistent) {
                setTimeout(() => (this.dialog.show = false), 3000);
            }
        },
    }));

    Alpine.data("helpModal", () => ({
        visible: false,
        title: "",
        content: "",

        open({ title, content }) {
            this.title = title;
            this.content = content;
            this.visible = true;
        },

        close() {
            this.visible = false;
            this.title = "";
            this.content = "";
        },
    }));
});

Alpine.start();
