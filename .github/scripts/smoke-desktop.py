"""Launch a native build twice and check its first committed conversation."""
from contextlib import closing, contextmanager
from pathlib import Path
from tempfile import TemporaryDirectory
import os
import plistlib
import sqlite3
import subprocess
import sys
import time


def wait_for_session(process, database):
    limit = time.monotonic() + 30
    while time.monotonic() < limit:
        if process.poll() is not None:
            raise RuntimeError(f"Application exited during startup ({process.returncode})")
        if database.is_file():
            try:
                with closing(sqlite3.connect(database.as_uri() + "?mode=ro", uri=True, timeout=1)) as db:
                    row = db.execute(
                        "SELECT p.session_id FROM ariamist_preferences p "
                        "JOIN ariamist_settings s ON s.key='last_session' AND s.value=p.session_id "
                        "WHERE p.model_id='ariamist.echo'"
                    ).fetchone()
                    if row and row[0]:
                        return row[0]
            except sqlite3.OperationalError:
                pass  # Creation of the database precedes the schema transaction.
        time.sleep(0.2)
    raise TimeoutError("No committed Echo session")


def check_windows_frame(pid):
    """Check the native frame and caption without moving the user's pointer."""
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

        # The system frame would draw a second outline outside the app's region.
        dwm = ct.WinDLL("dwmapi")
        frame_enabled = wt.BOOL()
        hr = dwm.DwmGetWindowAttribute(window, 1, ct.byref(frame_enabled), ct.sizeof(frame_enabled))
        if hr < 0 or frame_enabled.value:  # DWMWA_NCRENDERING_ENABLED
            raise RuntimeError(f"Expected no DWM frame, HRESULT={hr}, enabled={frame_enabled.value}")
        if not user32.IsZoomed(window):
            gdi = ct.WinDLL("gdi32")
            gdi.CreateRectRgn.restype = wt.HANDLE
            region = wt.HANDLE(gdi.CreateRectRgn(0, 0, 0, 0))
            if not region:
                raise ct.WinError(ct.get_last_error())
            try:
                if not user32.GetWindowRgn(window, region):
                    raise RuntimeError("Missing rounded window region")
                inset = round(3 * dpi / 96)
                for x in (inset, rect.right - 1 - inset):
                    for y in (inset, rect.bottom - 1 - inset):
                        if gdi.PtInRegion(region, x, y):
                            raise RuntimeError(f"Unclipped window corner at {x}, {y}")
                if not gdi.PtInRegion(region, rect.right // 2, inset):
                    raise RuntimeError("Window region clipped the title bar")
            finally:
                gdi.DeleteObject(region)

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


def launch(executable, environment, database, repair=None):
    with subprocess.Popen([executable], env=environment) as app:
        try:
            session = wait_for_session(app, database)
            time.sleep(2)
            assert session == wait_for_session(app, database)
            if sys.platform == "win32":
                check_windows_frame(app.pid)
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
            subprocess.run(["powershell.exe", "-NoProfile", "-Command",
                            "$v = (Get-Item -LiteralPath $env:ARIAMIST_EXE).VersionInfo; "
                            "if ($v.ProductName -cne 'Ariamist' -or $v.CompanyName -cne 'Ariamist') { exit 1 }"],
                           env={**env, "ARIAMIST_EXE": str(executable)}, check=True, timeout=30)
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
        info = plistlib.loads((destination / "Contents/Info.plist").read_bytes())
        if info["CFBundleDisplayName"] != "Ariamist" or info["CFBundleName"] != "Ariamist":
            raise RuntimeError("Unexpected macOS application name")
        yield destination / "Contents/MacOS/ariamist", Path.home() / "Library/Application Support/org.ariamist.app", None
    else:
        raise RuntimeError("Unsupported desktop platform")


if len(sys.argv) != 2:
    raise RuntimeError("Expected exactly one desktop artifact")
with TemporaryDirectory() as tmp:
    # Exercise the Linux package's /usr/bin link as the user invokes it.
    artifact = Path(sys.argv[1]).absolute() if sys.platform == "linux" else Path(sys.argv[1]).resolve(strict=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith("ARIAMIST_")}
    with installed(artifact, env, Path(tmp)) as (executable, data, repair):
        profile = data / "ariamist.sqlite3"
        if profile.exists():
            raise RuntimeError("Expected a fresh test profile")
        created = launch(executable, env, profile, repair)
        if created != launch(executable, env, profile):
            raise RuntimeError("Session changed on restart")
        print("Packaged app startup, initial Echo session and restart passed")
