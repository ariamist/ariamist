"""Install a debug APK on a fresh Pixel 5 AVD and check a committed Echo after process reclamation."""
from contextlib import closing
from pathlib import Path
from tempfile import TemporaryDirectory
import os
import sqlite3
import subprocess
import sys
import time

sdk = Path(os.environ["ANDROID_HOME"])
tools = sdk / "cmdline-tools/latest/bin"
package = "org.ariamist.app"
serial = "emulator-5584"
avd = "AriamistSmoke"
apk = Path(sys.argv[1]).resolve(strict=True)
evidence = Path(sys.argv[2])
evidence.mkdir(exist_ok=True, parents=True)


def adb(*args, check=True, timeout=20):
    return subprocess.run([sdk / "platform-tools/adb", "-s", serial, *args], check=check,
                          stdout=subprocess.PIPE, timeout=timeout).stdout


def shell(*args, check=True):
    return adb("shell", *args, check=check).decode().strip()


def wait_for(probe, timeout=30):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if emulator.poll() is not None:
            raise RuntimeError("Emulator exited")
        value = probe()
        if value:
            return value
        time.sleep(0.5)
    raise TimeoutError(f"Emulator did not reach {probe.__name__}")


def snapshot():
    # The AVD is created by this script. Only copy the disposable Echo database,
    # including its WAL, into a temporary directory outside the uploaded artifacts.
    with TemporaryDirectory() as tmp:
        path = Path(tmp) / "ariamist.sqlite3"
        for suffix in ("", "-wal"):
            filename = "files/" + path.name + suffix
            if shell("run-as", package, "test", "-s", filename, "&&", "echo", "present", check=False) == "present":
                Path(str(path) + suffix).write_bytes(adb("exec-out", "run-as", package, "cat", filename))
        if not path.exists():
            return None
        try:
            with closing(sqlite3.connect(path, timeout=1)) as db:
                settings = dict(db.execute("SELECT key,value FROM ariamist_settings"))
                count, = db.execute("SELECT count(*) FROM agentkit_store_records WHERE instr(data, ?)",
                                    (b"Echo: resumecheck",)).fetchone()
                if settings.get("default_model") == "ariamist.echo" and settings.get("last_session"):
                    return settings["last_session"], count
        except sqlite3.DatabaseError:
            return None  # Startup or a checkpoint may have overlapped the two reads.


def committed():
    result = snapshot()
    return result if result and result[1] else None


def start():
    shell("am", "start", "-W", "-n", package + "/.MainActivity")
    pid = wait_for(lambda: shell("pidof", package, check=False))
    wait_for(snapshot)
    time.sleep(1.5)
    return pid


def exercise():
    adb("wait-for-device", timeout=120)
    if adb("emu", "avd", "name").decode().splitlines()[0] != avd:
        raise RuntimeError("Another emulator owns the selected port")
    wait_for(lambda: shell("getprop", "sys.boot_completed") == "1", timeout=180)
    if "1080x2340" not in shell("wm", "size"):
        raise RuntimeError("Unexpected Pixel 5 geometry")
    shell("input", "keyevent", "82")
    adb("install", apk, timeout=120)
    first = start()
    shell("input", "tap", "310", "1930")
    time.sleep(1)
    shell("input", "text", "resumecheck")
    time.sleep(0.5)
    shell("input", "tap", "959", "1306")
    original = wait_for(committed)
    time.sleep(1)
    shell("input", "keyevent", "KEYCODE_HOME")
    time.sleep(2)
    shell("am", "kill", "--user", "0", package)
    wait_for(lambda: not shell("pidof", package, check=False))
    second = start()
    if first == second or wait_for(committed) != original:
        raise RuntimeError("Session or reply changed after process reclamation")
    (evidence / "restart.png").write_bytes(adb("exec-out", "screencap", "-p"))
    print("Android API 35 x86_64 Echo, background process reclamation and cold restart passed")


with TemporaryDirectory() as tmp:
    env = dict(os.environ, ANDROID_AVD_HOME=tmp)
    devices = subprocess.check_output([sdk / "platform-tools/adb", "devices"], text=True)
    if serial in devices:
        raise RuntimeError("Emulator port already in use")
    subprocess.run([tools / "avdmanager", "create", "avd", "-n", avd, "-k",
                    "system-images;android-35;default;x86_64", "-d", "pixel_5"], env=env, input=b"no\n", check=True)
    with subprocess.Popen([sdk / "emulator/emulator", "-avd", avd, "-port", "5584",
                           "-no-window", "-no-audio", "-no-boot-anim", "-no-snapshot", "-gpu", "swiftshader",
                           "-cores", "2"], env=env) as emulator:
        try:
            exercise()
        finally:
            emulator.terminate()
            try:
                emulator.wait(timeout=15)
            except subprocess.TimeoutExpired:
                emulator.kill()
