#!/usr/bin/env python3
"""The emulator version our checks use, from .github/emulator.json.

    emulator_pin.py           print it as environment lines, for "$GITHUB_ENV"
    emulator_pin.py --update  move it to the newest release, if there is a newer one

Docker pulls the image by its digest; the release check also runs a script from the
emulator's source, at the commit. The version is there for readers and comparing.
"""

import json
import os
from pathlib import Path
import re
import sys
import urllib.request

PIN = Path(__file__).resolve().parents[2] / ".github" / "emulator.json"
REPO = "DrewFerg11/Split-Flap-Display-Emulator"
IMAGE = "drewferg11/split-flap-display-emulator"
FORMATS = {"version": r"\d+\.\d+\.\d+", "digest": r"sha256:[0-9a-f]{64}", "commit": r"[0-9a-f]{40}"}


def check(pin):
    for key, pattern in FORMATS.items():
        if not re.fullmatch(pattern, str(pin.get(key))):
            raise SystemExit(f"emulator {key} is not valid: {pin.get(key)!r}")
    return pin


def environment(pin):
    return (
        f"EMULATOR_VERSION={pin['version']}\n"
        f"EMULATOR_COMMIT={pin['commit']}\n"
        f"FLAPSIM_IMAGE=ghcr.io/{IMAGE}@{pin['digest']}\n"
    )


def fetch(url, headers=None):
    request = urllib.request.Request(url, headers=headers or {})
    with urllib.request.urlopen(request, timeout=30) as response:
        return response.headers, json.load(response)


def github(path):
    token = os.environ.get("GH_TOKEN")
    return fetch(f"https://api.github.com/repos/{REPO}/{path}", {"Authorization": f"Bearer {token}"} if token else {})[1]


def published_digest(version):
    token = fetch(f"https://ghcr.io/token?scope=repository:{IMAGE}:pull")[1]["token"]
    accept = "application/vnd.oci.image.index.v1+json, application/vnd.docker.distribution.manifest.list.v2+json"
    headers, _ = fetch(
        f"https://ghcr.io/v2/{IMAGE}/manifests/{version}", {"Authorization": f"Bearer {token}", "Accept": accept}
    )
    return headers["Docker-Content-Digest"]


def newer(pin):
    """The newest release as a pin, or None if we already have it."""
    release = github("releases/latest")  # never a draft or pre-release
    version = release["tag_name"].removeprefix("v")
    if not re.fullmatch(FORMATS["version"], version):
        raise SystemExit(f"unexpected release tag: {release['tag_name']!r}")
    if [int(n) for n in version.split(".")] <= [int(n) for n in pin["version"].split(".")]:
        return None
    digest = published_digest(version)
    # The release run records what it published. A tag moved later wouldn't match.
    if digest not in release["body"]:
        raise SystemExit(f"the image tagged {version} is {digest}, which its release notes don't list")
    return check({"version": version, "digest": digest, "commit": github(f"commits/v{version}")["sha"]})


def main(arguments):
    pin = check(json.loads(PIN.read_text(encoding="utf-8")))
    if arguments != ["--update"]:
        print(environment(pin), end="")
        return
    found = newer(pin)
    if found:
        PIN.write_text(json.dumps(found, indent=4) + "\n", encoding="utf-8", newline="\n")
    print(f"{pin['version']} -> {found['version']}" if found else f"{pin['version']} is the newest", file=sys.stderr)


if __name__ == "__main__":
    main(sys.argv[1:])
