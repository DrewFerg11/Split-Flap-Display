"""Every timezone the settings page offers must be one the display can use, and must be the
offset its own name says. Uses the C library's reading of each rule, as the firmware does."""

import json
import os
from pathlib import Path
import re
import time
import unittest

ZONES = json.loads(
    (Path(__file__).resolve().parents[2] / "src" / "web" / "timezones.json").read_text(encoding="utf-8")
)
JANUARY = 1767268800  # 2026-01-01 12:00 UTC
JULY = 1782907200  # 2026-07-01 12:00 UTC


def offsets(rule):
    """Minutes ahead of UTC in January and in July."""
    os.environ["TZ"] = rule
    time.tzset()
    return tuple(time.localtime(moment).tm_gmtoff // 60 for moment in (JANUARY, JULY))


@unittest.skipUnless(hasattr(time, "tzset"), "needs tzset")
class TimezoneListTest(unittest.TestCase):
    def setUp(self):
        self.saved = os.environ.get("TZ")

    def tearDown(self):
        if self.saved is None:
            os.environ.pop("TZ", None)
        else:
            os.environ["TZ"] = self.saved
        time.tzset()

    def test_every_rule_is_the_offset_its_name_says(self):
        for name, rule in ZONES.items():
            # A rule the C library can't read silently becomes UTC, so check its shape first
            self.assertRegex(rule, r"^(<[+-]\d+>|[A-Z]{3,5})-?\d+(:\d\d)?(\D.*)?$", name)
            sign, hours, minutes = re.search(r"\(GMT([+\-±])(\d+)(?::(\d\d))?\)$", name).groups()
            named = (int(hours) * 60 + int(minutes or 0)) * (-1 if sign == "-" else 1)
            self.assertIn(named, offsets(rule), name)
            for offset in offsets(rule):
                self.assertIn(offset - named, (0, 60), name)

    def test_summer_time_only_where_it_is_used(self):
        def has_summer_time(name):
            january, july = offsets(ZONES[name])
            return january != july

        for name in ("UK / Ireland / Portugal (GMT+0)", "Central European Time (GMT+1)", "Adelaide (GMT+9:30)"):
            self.assertTrue(has_summer_time(name), name)
        # Brazil ended summer time in 2019, Mexico in 2022
        for name in ("Brazil / Argentina (GMT-3)", "Mexico City (GMT-6)", "India / Sri Lanka (GMT+5:30)"):
            self.assertFalse(has_summer_time(name), name)

    def test_names_people_already_saved_are_still_there(self):
        # The display saves the name. Renaming one would send its owners back to UTC.
        for name in (
            "UTC (GMT±0)",
            "Central European Time (GMT+1)",
            "Brazil / Argentina (GMT-3)",
            "Eastern US / Colombia (GMT-5)",
            "Sydney / Guam (GMT+10)",
            "Baker Island (GMT-12)",
        ):
            self.assertIn(name, ZONES)


if __name__ == "__main__":
    unittest.main()
