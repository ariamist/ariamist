"""Launch a native build twice and check its first committed conversation."""
from contextlib import closing, contextmanager
from pathlib import Path
from tempfile import TemporaryDirectory
import os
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
                    settings = dict(db.execute("SELECT key,value FROM ariamist_settings"))
                    if settings.get("last_session") and settings.get("default_model") == "ariamist.echo":
                        return settings["last_session"]
            except sqlite3.OperationalError:
                pass  # Creation of the database precedes the schema transaction.
        time.sleep(0.2)
    raise TimeoutError("No committed Echo session")


def launch(executable, environment, database):
    with subprocess.Popen([executable], env=environment) as app:
        try:
            session = wait_for_session(app, database)
            time.sleep(2)
            assert session == wait_for_session(app, database)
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
        executable = Path(env["ProgramFiles"]) / "ariamist/ariamist.exe"
        data = Path(env["LOCALAPPDATA"]) / "ariamist/data"
        if executable.parent.exists() or data.exists() or not package.match("*-Setup-*.exe"):
            raise RuntimeError("Expected a fresh Windows installation and one WiX bundle")

        def setup(action):
            subprocess.run([package, "-" + action, "-quiet", "-norestart"], env=env, check=True, timeout=180)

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
        created = launch(executable, env, profile)
        if repair:
            repair()
        if created != launch(executable, env, profile):
            raise RuntimeError("Session changed on restart")
        print("Packaged app startup, initial Echo session and restart passed")
