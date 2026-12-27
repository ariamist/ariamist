"""Exercise task notifications against a private desktop notification service."""
import os
import shutil
import subprocess
import sys

if len(sys.argv) == 2:
    if not shutil.which("dbus-run-session"):
        sys.exit(77)
    os.execvp("dbus-run-session", ["dbus-run-session", "--", sys.executable, __file__, sys.argv[1], "private"])

try:
    from gi.repository import Gio, GLib
except ImportError:
    sys.exit(77)

service = "org.freedesktop.Notifications"
connection = Gio.bus_get_sync(Gio.BusType.SESSION)
interface = Gio.DBusNodeInfo.new_for_xml("""
<node><interface name="org.freedesktop.Notifications">
  <method name="GetCapabilities"><arg type="as" direction="out"/></method>
  <method name="Notify">
    <arg type="s"/><arg type="u"/><arg type="s"/><arg type="s"/><arg type="s"/>
    <arg type="as"/><arg type="a{sv}"/><arg type="i"/><arg type="u" direction="out"/>
  </method>
</interface></node>
""")
received = []


def call(bus, sender, path, name, method, params, request):
    if method == "GetCapabilities":
        request.return_value(GLib.Variant("(as)", (["body"],)))
    else:
        received.append(params.unpack()[3:5])
        request.return_value(GLib.Variant("(u)", (1,)))


connection.register_object("/org/freedesktop/Notifications", interface.interfaces[0], call)
connection.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                     "RequestName", GLib.Variant("(su)", (service, 0)), None, Gio.DBusCallFlags.NONE, 3000)
loop = GLib.MainLoop()
with subprocess.Popen([sys.argv[1], "notifications"]) as proc:
    GLib.timeout_add(50, lambda: True if proc.poll() is None else loop.quit())
    loop.run()
    assert proc.returncode == 0, proc.returncode
assert received == [("Ariamist", "Task completed")], received
