"""Sign a disposable Release copy and test Echo recovery on a fresh AOSP Pixel 5 AVD."""
from contextlib import closing
from pathlib import Path
from tempfile import TemporaryDirectory
import json
import os
import re
import secrets
import sqlite3
import subprocess
import sys
import time
import xml.etree.ElementTree as ET

from smoke_profile import committed_session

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


def snapshot(*, require_echo=False):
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
                session = committed_session(db, require_echo=require_echo)
                if not session:
                    return None
                settings = dict(db.execute("SELECT key,value FROM ariamist_settings"))
                count, = db.execute("SELECT count(*) FROM agentkit_store_records WHERE instr(data, ?)",
                                    (b"Echo: resumecheck",)).fetchone()
                tree = json.loads(settings.get("project_tree/v1", "{}"))
                if any(k.startswith("workspace/") for k in settings):
                    raise RuntimeError("Unexpected desktop folder binding on Android")
                return session, count, tree
        except sqlite3.DatabaseError:
            return None  # Startup or a checkpoint may have overlapped the two reads.


def committed():
    # Streaming can persist the reply before the final run records. Compare
    # snapshots only after the UI shows a single completed Echo answer.
    labels = [node["text"] for node in nodes_now()]
    if labels.count("Echo: resumecheck") != 1 or "Completed" not in labels:
        return None
    result = snapshot(require_echo=True)
    return result if result and result[1] else None


def start():
    shell("am", "start", "-W", "-n", package + "/.MainActivity")
    pid = wait_for(lambda: shell("pidof", package, check=False))
    wait_for(snapshot)
    time.sleep(1.5)
    return pid


def parse_ui_xml(data):
    root = ET.fromstring(data)
    nodes = []
    for el in root.iter("node"):
        match = re.fullmatch(r"\[(\d+),(\d+)\]\[(\d+),(\d+)\]", el.get("bounds", ""))
        if not match:
            continue
        x1, y1, x2, y2 = (int(value) for value in match.groups())
        if x2 <= x1 or y2 <= y1:
            continue
        nodes.append({
            "text": el.get("text") or "",
            "desc": el.get("content-desc") or "",
            "class": el.get("class") or "",
            "clickable": el.get("clickable") == "true",
            "enabled": el.get("enabled") == "true",
            "bounds": (x1, y1, x2, y2),
        })
    return nodes


def center_of(bounds):
    return ((bounds[0] + bounds[2]) // 2, (bounds[1] + bounds[3]) // 2)


def quickstep_wait_point(nodes):
    # The stock Pixel launcher can stall on first boot. Never dismiss an app failure.
    if not any(n["text"] == "Quickstep isn't responding" for n in nodes):
        return None
    return next((center_of(n["bounds"]) for n in nodes
                 if n["class"] == "android.widget.Button" and n["clickable"] and n["enabled"]
                 and n["text"] == "Wait"), None)


def read_nodes():
    shell("rm", "-f", "/data/local/tmp/ariamist-ui.xml")
    shell("uiautomator", "dump", "/data/local/tmp/ariamist-ui.xml", check=False)
    data = adb("exec-out", "cat", "/data/local/tmp/ariamist-ui.xml", check=False)
    try:
        return parse_ui_xml(data)
    except ET.ParseError:
        return []


def nodes_now():
    # Quickstep may stall after the keyboard opens, not just at first launch.
    nodes = read_nodes()
    point = quickstep_wait_point(nodes)
    if point:
        shell("input", "tap", str(point[0]), str(point[1]))
        return []
    return nodes


def text_point(nodes, label, icon=False):
    matches = []
    for node in nodes:
        if not node["enabled"]:
            continue
        width = node["bounds"][2] - node["bounds"][0]
        if icon:
            ok = node["text"] == label or node["desc"] == label
            ok = ok and width < 200
        else:
            ok = node["text"] == label
        if ok:
            matches.append(node)
    if not matches:
        return None
    chosen = min(matches, key=lambda node: (node["bounds"][2] - node["bounds"][0]) *
                 (node["bounds"][3] - node["bounds"][1]))
    return center_of(chosen["bounds"])


def row_action_point(nodes, anchor_text):
    anchors = [n for n in nodes if n["enabled"] and n["text"] == anchor_text]
    if not anchors:
        return None
    anchor = min(anchors, key=lambda n: n["bounds"][2] - n["bounds"][0])
    _, ay1, ax2, ay2 = anchor["bounds"]
    cy = (ay1 + ay2) // 2
    candidates = []
    for node in nodes:
        if not node["enabled"] or not node["clickable"]:
            continue
        x1, y1, x2, y2 = node["bounds"]
        if y1 <= cy <= y2 and x2 > ax2 and (x2 - x1) < 240:
            candidates.append(node)
    if not candidates:
        return None
    right = max(n["bounds"][2] for n in candidates)
    return (right - 22, cy)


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
    shell("settings", "put", "secure", "show_ime_with_hard_keyboard", "1")
    shell("input", "keyevent", "82")
    with TemporaryDirectory() as signing:
        adb("install", sign_for_emulator(Path(signing)), timeout=120)
    if "DEBUGGABLE" in shell("dumpsys", "package", package):
        raise RuntimeError("Expected a non-debuggable Release package")

    def tap_point(point):
        shell("input", "tap", str(point[0]), str(point[1]))
        time.sleep(0.8)

    def tap_label(label, icon=False):
        tap_point(wait_for(lambda: text_point(nodes_now(), label, icon), timeout=15))

    first = start()
    # The store opens before the first interactive frame. Wait for the actual
    # composer and its window, then locate Send again after the IME resizes it.
    def composer():
        nodes = nodes_now()
        if not any("mCurrentFocus" in line and package in line
                   for line in shell("dumpsys", "window").splitlines()):
            return None
        return next((center_of(n["bounds"]) for n in nodes
                     if n["enabled"] and n["class"] == "android.widget.EditText" and n["desc"] == "Message"), None)

    # Select Echo explicitly in the disposable profile. The composer may
    # already display Echo as a fallback without a saved manual choice.
    wait_for(composer, timeout=45)

    def picker():
        nodes = nodes_now()
        return text_point(nodes, "Choose an available model") or text_point(nodes, "Echo (local)")

    def echo_option():
        nodes = nodes_now()
        if not text_point(nodes, "Show flat list"):
            return None
        # The menu opens above the composer, which can show the same label.
        return min((center_of(n["bounds"]) for n in nodes if n["enabled"] and n["text"] == "Echo (local)"),
                   key=lambda point: point[1], default=None)

    tap_point(wait_for(picker, timeout=15))
    tap_point(wait_for(echo_option, timeout=15))

    def echo_selected():
        return snapshot(require_echo=True)

    wait_for(echo_selected)
    for _ in range(3):
        x, y = wait_for(composer, timeout=45)
        shell("input", "tap", str(x), str(y))
        try:
            wait_for(lambda: "mInputShown=true" in shell("dumpsys", "input_method"), timeout=12)
            break
        except TimeoutError:
            continue
    else:
        raise RuntimeError("Android composer did not open the keyboard")
    wait_for(composer)
    shell("input", "text", "resumecheck")
    x, y = wait_for(lambda: text_point(nodes_now(), "Send", icon=True), timeout=20)
    shell("input", "tap", str(x), str(y))
    original = wait_for(committed)
    shell("input", "keyevent", "KEYCODE_HOME")
    time.sleep(2)
    shell("am", "kill", "--user", "0", package)
    wait_for(lambda: not shell("pidof", package, check=False))
    second = start()
    if first == second or wait_for(committed) != original:
        raise RuntimeError("Session or reply changed after process reclamation")
    (evidence / "restart.png").write_bytes(adb("exec-out", "screencap", "-p"))
    # Pixel 5, portrait, English. Resolve live accessibility node bounds so
    # title-bar and row sizing changes do not invalidate fixed pixel taps.
    def tap_row_action(anchor):
        point = wait_for(lambda: row_action_point(nodes_now(), anchor), timeout=15)
        tap_point(point)

    def open_sidebar():
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            nodes = nodes_now()
            if text_point(nodes, "Projects"):
                return
            if not text_point(nodes, "Initializing AgentRuntime..."):
                point = text_point(nodes, "Sidebar", icon=True)
                if point:
                    tap_point(point)
                    if text_point(nodes_now(), "Projects"):
                        return
            time.sleep(0.5)
        raise TimeoutError("Emulator did not open sidebar")

    def name(value):
        def name_field():
            return next((n for n in nodes_now() if n["enabled"] and n["class"] == "android.widget.EditText"
                         and n["desc"] != "Search"), None)

        edit = wait_for(name_field, timeout=15)
        tap_point(center_of(edit["bounds"]))
        for _ in range(3):
            try:
                wait_for(lambda: "mInputShown=true" in shell("dumpsys", "input_method"), timeout=8)
                break
            except TimeoutError:
                edit = name_field()
                if edit:
                    tap_point(center_of(edit["bounds"]))
        shell("input", "text", value)
        time.sleep(0.5)
        tap_label("Save")

    def tree_named(label):
        result = snapshot()
        if not result:
            return None
        tree = result[2]
        return next((item for item in tree.get("nodes", []) if item["name"] == label), None)

    open_sidebar()
    tap_label("New project or group", icon=True)
    tap_label("New group")
    name("mobile")
    wait_for(lambda: tree_named("mobile"), timeout=20)
    tap_row_action("mobile")
    tap_label("New project")
    name("project")
    wait_for(lambda: (tree_named("project") or {}).get("parent") ==
             (tree_named("mobile") or {}).get("id", ""), timeout=20)
    tap_row_action("project")
    tap_label("New chat")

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
    open_sidebar()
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
        except Exception:
            # Save diagnostics only for the disposable AVD created by this test.
            if adb("emu", "avd", "name", check=False).decode().splitlines()[:1] == [avd]:
                (evidence / "failure.png").write_bytes(adb("exec-out", "screencap", "-p", check=False))
                (evidence / "failure-ui.json").write_text(json.dumps(read_nodes(), indent=2))
            raise
        finally:
            emulator.terminate()
            try:
                emulator.wait(timeout=15)
            except subprocess.TimeoutExpired:
                emulator.kill()
