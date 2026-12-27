"""Opt-in Linux test with an isolated Wayland compositor and FileChooser portal."""
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import time

if len(sys.argv) == 2:
    if not shutil.which("dbus-run-session") or not shutil.which("kwin_wayland"):
        sys.exit(77)
    with tempfile.TemporaryDirectory(prefix="ariamist-wayland-") as tmp:
        env = dict(os.environ, HOME=tmp, XDG_RUNTIME_DIR=tmp, XDG_DATA_HOME=tmp, XDG_CACHE_HOME=tmp,
                   XDG_CONFIG_HOME=tmp, XDG_SESSION_TYPE="wayland", WAYLAND_DISPLAY="wayland-ariamist",
                   GDK_BACKEND="wayland", GTK_A11Y="none", GSK_RENDERER="cairo", LIBGL_ALWAYS_SOFTWARE="1")
        for name in ("DISPLAY", "WAYLAND_SOCKET", "DBUS_SESSION_BUS_ADDRESS", "SESSION_MANAGER"):
            env.pop(name, None)
        sys.exit(subprocess.call(["dbus-run-session", "--", sys.executable, __file__, sys.argv[1], tmp], env=env))

try:
    from gi.repository import Gio, GLib
except ImportError:
    sys.exit(77)

folder = Path(sys.argv[2])
connection = Gio.bus_get_sync(Gio.BusType.SESSION)
interface = Gio.DBusNodeInfo.new_for_xml("""
<node><interface name="org.freedesktop.portal.FileChooser">
  <property name="version" type="u" access="read"/>
  <method name="OpenFile">
    <arg type="s"/><arg type="s"/><arg type="a{sv}"/><arg type="o" direction="out"/>
  </method>
</interface></node>
""")
parents = []


def choose(bus, sender, path, name, method, params, request):
    parent, title, options = params.unpack()
    parents.append((parent, options.get("directory")))
    handle = "/org/freedesktop/portal/desktop/request/" + sender[1:].replace(".", "_") + "/" + options["handle_token"]
    request.return_value(GLib.Variant("(o)", (handle,)))

    def respond():
        bus.emit_signal(sender, handle, "org.freedesktop.portal.Request", "Response",
                        GLib.Variant("(ua{sv})", (0, {"uris": GLib.Variant("as", [folder.as_uri()])})))
        return False
    GLib.timeout_add(80, respond)


connection.register_object("/org/freedesktop/portal/desktop", interface.interfaces[0], choose,
                           lambda *args: GLib.Variant("u", 4))
connection.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
                     GLib.Variant("(su)", ("org.freedesktop.portal.Desktop", 0)), None, Gio.DBusCallFlags.NONE, 3000)
socket = os.environ["WAYLAND_DISPLAY"]
server = subprocess.Popen(["kwin_wayland", "--virtual", "--socket", socket, "--no-lockscreen"], start_new_session=True)
try:
    for _ in range(100):
        if (folder / socket).is_socket():
            break
        time.sleep(.05)
    assert (folder / socket).is_socket(), "No Wayland socket"
    loop = GLib.MainLoop()
    env = dict(os.environ, ARIAMIST_TEST_MODE="picker", ARIAMIST_TEST_URL="", ARIAMIST_TEST_TOKEN="")
    with subprocess.Popen([sys.argv[1], "protocols"], env=env) as app:
        GLib.timeout_add(50, lambda: True if app.poll() is None else loop.quit())
        GLib.timeout_add_seconds(12, loop.quit)
        loop.run()
        if app.poll() is None:
            app.kill()
        assert app.wait() == 0, parents
    assert len(parents) == 1 and parents[0][1] and parents[0][0].startswith("wayland:") and len(parents[0][0]) > 8, parents
finally:
    if server.poll() is None:
        os.killpg(server.pid, signal.SIGTERM)
        server.wait(timeout=5)
