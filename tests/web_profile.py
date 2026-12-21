"""Exercise the browser profile adapter against a temporary HuxerUI file."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

if not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
    sys.exit(77)

with tempfile.TemporaryDirectory() as folder:
    path = Path(folder, "test.cbor")
    for mode in ("web-write", "web-read", "web-corrupt"):
        if mode == "web-corrupt":
            path.write_bytes(b"invalid")
        env = dict(os.environ, ARIAMIST_TEST_PROFILE=str(path), ARIAMIST_TEST_MODE=mode,
                   ARIAMIST_TEST_URL="", ARIAMIST_TEST_TOKEN="", ARIAMIST_MODEL="",
                   ARIAMIST_BASE_URL="", ARIAMIST_API_KEY="", XDG_DATA_HOME=folder)
        subprocess.run([sys.argv[1], "protocols"], env=env, check=True, timeout=15)
    assert path.read_bytes() == b"invalid"
