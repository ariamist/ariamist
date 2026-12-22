"""Keep Linux integration tests off the user's desktop while using native GTK services."""
import atexit
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time


def isolate_display():
    if os.environ.get("ARIAMIST_TEST_USE_DISPLAY") == "1":
        return

    # Reuse one virtual display across all subprocesses in this scenario.
    os.environ.pop("DISPLAY", None)
    os.environ.pop("WAYLAND_DISPLAY", None)
    if (wrapper := shutil.which("xvfb-run")) and shutil.which("xauth"):
        os.environ.update(GDK_BACKEND="x11", ARIAMIST_TEST_USE_DISPLAY="1")
        os.execv(wrapper, [wrapper, "-a", sys.executable, *sys.argv])

    daemon = shutil.which("gtk4-broadwayd")
    if not daemon:
        print("Install xvfb-run and xauth or gtk4-broadwayd to run native integration tests.")
        sys.exit(77)

    # Both GTK and the Broadway viewer use sockets inside a private directory.
    # No HTTP port or desktop display is exposed.
    runtime = tempfile.TemporaryDirectory(prefix="ariamist-display-")
    atexit.register(runtime.cleanup)
    root = Path(runtime.name)
    os.environ.update(XDG_RUNTIME_DIR=runtime.name, GDK_BACKEND="broadway", BROADWAY_DISPLAY=":0")
    server = subprocess.Popen([daemon, "-u", root / "viewer.sock", ":0"], stdout=subprocess.DEVNULL)

    @atexit.register
    def stop():
        server.terminate()
        server.wait()

    deadline = time.monotonic() + 5
    while not (root / "broadway1.socket").is_socket():
        if server.poll() is not None or time.monotonic() >= deadline:
            raise RuntimeError("Private GTK display failed to start")
        time.sleep(0.01)
