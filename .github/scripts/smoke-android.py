"""Sign a disposable Release copy and test Echo recovery on a fresh AOSP Pixel 5 AVD."""
from contextlib import closing
from pathlib import Path
from tempfile import TemporaryDirectory
import json
import os
import secrets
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


def sign_for_emulator(directory):
    signer = sdk / "build-tools/35.0.0/apksigner"
    store = directory / "temporary.p12"
    signed = directory / "test.apk"
    env = dict(os.environ, TEST_STORE_PASSWORD=secrets.token_hex(24))
    subprocess.run(["keytool", "-genkeypair", "-keystore", store, "-storetype", "PKCS12",
                    "-alias", "emulator", "-dname", "CN=Ariamist Emulator", "-validity", "2",
                    "-keyalg", "RSA", "-keysize", "2048", "-storepass:env", "TEST_STORE_PASSWORD"],
                   env=env, check=True)
    subprocess.run([signer, "sign", "--ks", store, "--ks-pass", "env:TEST_STORE_PASSWORD",
                    "--out", signed, apk], env=env, check=True)
    subprocess.run([signer, "verify", signed], check=True)
    return signed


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
            filename = f"/data/user/0/{package}/files/" + path.name + suffix
            if shell("test", "-s", filename, "&&", "echo", "present", check=False) == "present":
                Path(str(path) + suffix).write_bytes(adb("exec-out", "cat", filename))
        if not path.exists():
            return None
        try:
            with closing(sqlite3.connect(path, timeout=1)) as db:
                settings = dict(db.execute("SELECT key,value FROM ariamist_settings"))
                count, = db.execute("SELECT count(*) FROM agentkit_store_records WHERE instr(data, ?)",
                                    (b"Echo: resumecheck",)).fetchone()
                if settings.get("default_model") == "ariamist.echo" and settings.get("last_session"):
                    tree = json.loads(settings.get("project_tree/v1", "{}"))
                    if any(k.startswith("workspace/") for k in settings):
                        raise RuntimeError("Unexpected desktop folder binding on Android")
                    return settings["last_session"], count, tree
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


def check_avd():
    if adb("emu", "avd", "name").decode().splitlines()[:1] != [avd]:
        raise RuntimeError("Another emulator owns the selected port")
    # Only the AOSP test emulator created below, never a connected phone. The
    # production APK stays non-debuggable and keeps its normal sandbox.
    if shell("getprop", "ro.kernel.qemu") != "1" or shell("getprop", "ro.debuggable") != "1":
        raise RuntimeError("Expected the disposable AOSP test emulator")


def wait_for_test_profile():
    # adbd can close its connection before answering the restart request.
    # Check the reconnected daemon itself before trying again.
    for attempt in range(3):
        check_avd()
        if shell("id", "-u") == "0":
            return
        adb("root", check=False)
        adb("wait-for-device", timeout=60)
        try:
            wait_for(lambda: shell("id", "-u", check=False) == "0", timeout=10)
        except TimeoutError:
            print(f"Test emulator profile unavailable after attempt {attempt + 1}")
            continue
        check_avd()
        return
    raise RuntimeError("Cannot inspect the AOSP test profile")


def exercise():
    adb("wait-for-device", timeout=120)
    wait_for(lambda: shell("getprop", "sys.boot_completed") == "1", timeout=180)
    if "1080x2340" not in shell("wm", "size"):
        raise RuntimeError("Unexpected Pixel 5 geometry")
    wait_for_test_profile()
    shell("input", "keyevent", "82")
    with TemporaryDirectory() as signing:
        adb("install", sign_for_emulator(Path(signing)), timeout=120)
    if "DEBUGGABLE" in shell("dumpsys", "package", package):
        raise RuntimeError("Expected a non-debuggable Release package")
    first = start()
    # The send button moves when the IME appears. A cold AVD can take several
    # seconds to focus the editor and finish laying out the keyboard.
    for _ in range(3):
        shell("input", "tap", "310", "1930")
        try:
            wait_for(lambda: "mInputShown=true" in shell("dumpsys", "input_method"), timeout=5)
            break
        except TimeoutError:
            continue
    else:
        raise RuntimeError("Android composer did not open the keyboard")
    time.sleep(0.5)
    shell("input", "text", "resumecheck")
    time.sleep(1)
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
    # Pixel 5, portrait, English. Make a group, a nested project and a chat using touch menus.
    def tap(x, y):
        shell("input", "tap", str(x), str(y))
        time.sleep(0.8)

    def name(value):
        shell("input", "text", value)
        time.sleep(0.5)
        tap(864, 902)

    tap(246, 205)
    tap(997, 369)
    tap(819, 489)
    name("mobile")
    tap(990, 719)
    tap(753, 952)
    name("project")
    tap(989, 826)
    tap(750, 950)

    def saved_project():
        result = snapshot()
        if not result or result[0] == original[0]:
            return None
        session, _, tree = result
        nodes = {item["name"]: item for item in tree.get("nodes", [])}
        if "project" not in nodes or "mobile" not in nodes or session not in tree.get("chats", {}):
            return None
        project = nodes["project"]
        if (project["parent"] != nodes["mobile"]["id"] or project["roots"] or
                tree["chats"][session]["project"] != project["id"]):
            raise RuntimeError("Unexpected project hierarchy or folder binding")
        return session, tree

    saved = wait_for(saved_project)
    shell("am", "force-stop", package)
    start()
    if wait_for(saved_project) != saved:
        raise RuntimeError("Lost Android project after restart")
    tap(246, 205)
    (evidence / "projects.png").write_bytes(adb("exec-out", "screencap", "-p"))
    print("Android API 35 x86_64 Echo, project tree, background process reclamation and cold restart passed")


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
