"""Install a UF2 to the FreeWili 2 SD card: wilibsp's `fw install-app`, made
reliable on macOS.

macOS creates /Volumes/<name> as a root-owned placeholder a moment before the
card is mounted on it. fw.py starts writing as soon as the folder appears and
fails with "PermissionError: [Errno 13] Permission denied: '/Volumes/NO
NAME/apps'". This waits until the volume is really mounted.

    .venv/bin/python tools/install_app.py build/lgremote.uf2 --folder ir \
        --port /dev/cu.usbmodemFX01871

Needs pyserial (and pyfwfinder, unless --port is given) in the venv.
"""
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "wilibsp", "tools"))
import fw  # noqa: E402

_orig_wait = fw._wait_for_sd


def _wait_mounted(baseline, timeout=25, poll=0.25):
    volume = _orig_wait(baseline, timeout, poll)
    deadline = time.monotonic() + timeout
    while not os.path.ismount(volume):
        if time.monotonic() > deadline:
            raise RuntimeError(f"{volume} appeared but was never mounted")
        time.sleep(poll)
    print(f"mounted: {volume}")
    return volume


fw._wait_for_sd = _wait_mounted
sys.argv = ["fw.py", "install-app"] + sys.argv[1:]
sys.exit(fw.main())
