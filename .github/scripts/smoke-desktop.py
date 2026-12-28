"""Launch a native build twice and check its first committed conversation."""
from contextlib import closing, contextmanager
from pathlib import Path
from tempfile import TemporaryDirectory
import os
import sqlite3
import subprocess
import sys
import time

from smoke_profile import ECHO, committed_session


def wait_for_session(process, database, *, require_echo):
    limit = time.monotonic() + 30
    while time.monotonic() < limit:
        if process.poll() is not None:
            raise RuntimeError(f"Application exited during startup ({process.returncode})")
        if database.is_file():
            try:
                with closing(sqlite3.connect(database.as_uri() + "?mode=ro", uri=True, timeout=1)) as db:
                    session = committed_session(db, require_echo=require_echo)
                    if session:
                        return session
            except sqlite3.OperationalError:
                pass  # Creation of the database precedes the schema transaction.
        time.sleep(0.2)
    raise TimeoutError("Echo choice was not restored" if require_echo else "No committed last_session")


def configure_echo(database, session):
    # Only the disposable profile, with the first process stopped. Clear the
    # session choice so restart must actually read model/last and persist it.
    with closing(sqlite3.connect(database.as_uri() + "?mode=rw", uri=True)) as db, db:
        if not db.execute("SELECT 1 FROM ariamist_models WHERE model_id=?", (ECHO,)).fetchone():
            raise RuntimeError("Missing local Echo model in test profile")
        db.execute("INSERT OR REPLACE INTO ariamist_settings(key,value) VALUES('model/last',?)", (ECHO,))
        db.execute("DELETE FROM ariamist_preferences WHERE session_id=?", (session,))


def check_windows_snap_target(pid):
    """Check the installed window's native hit test without moving the user's pointer."""
    import ctypes as ct
    from ctypes import wintypes as wt

    user32 = ct.WinDLL("user32", use_last_error=True)
    windows = []

    @ct.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def collect(handle, _):
        window = wt.HWND(handle)
        owner = wt.DWORD()
        user32.GetWindowThreadProcessId(window, ct.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(window):
            rect = wt.RECT()
            if user32.GetClientRect(window, ct.byref(rect)):
                windows.append((rect.right * rect.bottom, window))
        return True

    # Use physical screen coordinates even when the runner scales its display.
    user32.SetThreadDpiAwarenessContext.restype = ct.c_void_p
    previous = user32.SetThreadDpiAwarenessContext(ct.c_void_p(-4))  # Per-monitor V2
    if not previous:
        raise ct.WinError(ct.get_last_error())
    try:
        if not user32.EnumWindows(collect, 0) or not windows:
            raise RuntimeError("No visible Ariamist window for Snap Layout test")
        _, window = max(windows, key=lambda pair: pair[0])
        dpi = user32.GetDpiForWindow(window)
        rect = wt.RECT()
        if not dpi or not user32.GetClientRect(window, ct.byref(rect)):
            raise ct.WinError(ct.get_last_error())
        # HuxerUI reserves three caption buttons at least 46 DIP wide.
        button = max(46 * dpi / 96, user32.GetSystemMetricsForDpi(30, dpi))  # SM_CXSIZE
        point = wt.POINT(round(rect.right - 1.5 * button), round(24 * dpi / 96))
        if not user32.ClientToScreen(window, ct.byref(point)):
            raise ct.WinError(ct.get_last_error())
        position = (point.x & 0xffff) | ((point.y & 0xffff) << 16)
        hit = ct.c_size_t()
        if not user32.SendMessageTimeoutW(window, 0x0084, 0, wt.LPARAM(position), 2, 2000, ct.byref(hit)):
            raise RuntimeError("WM_NCHITTEST did not complete")
        if hit.value != 9:  # HTMAXBUTTON
            raise RuntimeError(f"Expected HTMAXBUTTON for Snap Layouts, got {hit.value}")
        print("Native maximize button hit test passed")
    finally:
        user32.SetThreadDpiAwarenessContext(ct.c_void_p(previous))


def launch(executable, environment, database, repair=None, *, require_echo=False):
    with subprocess.Popen([executable], env=environment) as app:
        try:
            session = wait_for_session(app, database, require_echo=require_echo)
            time.sleep(2)
            if session != wait_for_session(app, database, require_echo=require_echo):
                raise RuntimeError("Session changed during startup")
            if sys.platform == "win32":
                check_windows_snap_target(app.pid)
            if repair:
                # The bundle must request a normal exit before it repairs the running app.
                repair()
                if app.poll() != 0:
                    raise RuntimeError(f"Repair did not close Ariamist cleanly (exit code {app.returncode})")
            return session
        finally:
            if app.poll() is None:
                app.terminate()
                try:
                    app.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    app.kill()


@contextmanager
def installed(package, env, root):
    if sys.platform == "linux":
        env.update(XDG_DATA_HOME=str(root), XDG_CACHE_HOME=str(root), XDG_CONFIG_HOME=str(root), GDK_BACKEND="x11")
        yield package, root / package.stem, None
        return
    if env.get("GITHUB_ACTIONS") != "true" or env.get("RUNNER_ENVIRONMENT") != "github-hosted":
        raise RuntimeError("Run Windows and macOS installer checks on a fresh hosted runner")
    if sys.platform == "win32":
        executable = Path(env["PROGRAMFILES"]) / "ariamist/ariamist.exe"
        data = Path(env["LOCALAPPDATA"]) / "ariamist/data"
        if executable.parent.exists() or data.exists() or not package.match("*-Setup-*.exe"):
            raise RuntimeError("Expected a fresh Windows installation and one WiX bundle")

        def setup(action):
            log = root / f"{action}.log"
            try:
                subprocess.run([package, "-" + action, "-quiet", "-norestart", "-log", log],
                               env=env, check=True, timeout=180)
            except subprocess.SubprocessError:
                for path in sorted(root.glob(f"{action}*.log")):
                    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
                        if "error 0x" in line.lower() or "Return value 3" in line:
                            print(f"{path.name}: {line}", file=sys.stderr)
                raise

        setup("install")
        try:
            yield executable, data, lambda: setup("repair")
        finally:
            setup("uninstall")
    elif sys.platform == "darwin":
        mount = root / "image"
        destination = root / "安装 测试" / "ariamist.app"
        destination.parent.mkdir()
        mount.mkdir()
        subprocess.run(["hdiutil", "attach", "-readonly", "-nobrowse", "-mountpoint", mount, package],
                       check=True, timeout=90)
        try:
            bundle, = mount.glob("*.app")
            subprocess.run(["ditto", bundle, destination], check=True, timeout=90)
        finally:
            subprocess.run(["hdiutil", "detach", mount], check=True, timeout=60)
        yield destination / "Contents/MacOS/ariamist", Path.home() / "Library/Application Support/org.ariamist.app", None
    else:
        raise RuntimeError("Unsupported desktop platform")


if len(sys.argv) != 2:
    raise RuntimeError("Expected exactly one desktop artifact")
with TemporaryDirectory() as tmp:
    artifact = Path(sys.argv[1]).resolve(strict=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith("ARIAMIST_")}
    with installed(artifact, env, Path(tmp)) as (executable, data, repair):
        profile = data / "ariamist.sqlite3"
        if profile.exists():
            raise RuntimeError("Expected a fresh test profile")
        created = launch(executable, env, profile, repair)
        configure_echo(profile, created)
        if created != launch(executable, env, profile, require_echo=True):
            raise RuntimeError("Session changed on restart")
        print("Packaged app startup, explicit Echo selection and session restart passed")
