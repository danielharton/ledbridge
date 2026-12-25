"""Plays BlueZ, with one LED strip and one paired phone, on a D-Bus of its own.

fake_bluez.py SOCKET LOG: listens on the Unix socket and logs what the strip receives.
"""

import socket
import subprocess
import sys
import threading

from gi.repository import Gio, GLib

SERVICE = "4c454442-7269-6467-6500-000000000001"
BASE = "0000%s-0000-1000-8000-00805f9b34fb"
ADAPTER = "/org/bluez/hci0"
STRIP = ADAPTER + "/dev_BE_00_00_00_00_01"
OTHER = ADAPTER + "/dev_BE_00_00_00_00_02"
PHONE = ADAPTER + "/dev_AA_00_00_00_00_03"
GATT = STRIP + "/service0010"
WRITE = GATT + "/char0011"

XML = """<node>
<interface name="org.freedesktop.DBus.ObjectManager"><method name="GetManagedObjects">
 <arg type="a{oa{sa{sv}}}" direction="out"/></method></interface>
<interface name="org.freedesktop.DBus.Properties"><method name="Get"><arg type="s" direction="in"/>
 <arg type="s" direction="in"/><arg type="v" direction="out"/></method></interface>
<interface name="org.bluez.Adapter1"><method name="StartDiscovery"/><method name="StopDiscovery"/>
 <method name="SetDiscoveryFilter"><arg type="a{sv}" direction="in"/></method></interface>
<interface name="org.bluez.Device1"><method name="Connect"/><method name="Disconnect"/>
 <method name="ConnectProfile"><arg type="s" direction="in"/></method></interface>
<interface name="org.bluez.GattCharacteristic1"><method name="WriteValue">
 <arg type="ay" direction="in"/><arg type="a{sv}" direction="in"/></method></interface>
<interface name="org.bluez.ProfileManager1"><method name="RegisterProfile">
 <arg type="o" direction="in"/><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/>
</method></interface>
</node>"""


def device(name, kind=None):
    d = {"Name": GLib.Variant("s", name), "Connected": GLib.Variant("b", False),
         "Paired": GLib.Variant("b", kind is not None),
         "ServicesResolved": GLib.Variant("b", False)}
    if kind is not None:
        d["Class"] = GLib.Variant("u", kind)
    return {"org.bluez.Device1": d}


objects = {
    ADAPTER: {"org.bluez.Adapter1": {"Powered": GLib.Variant("b", True)}},
    STRIP: device("LEDBLE-01-FA4E"),
    OTHER: device("Headphones"),
    PHONE: device("Test phone", 0x5A020C),
    GATT: {"org.bluez.GattService1": {"UUID": GLib.Variant("s", BASE % "ffe0")}},
    WRITE: {"org.bluez.GattCharacteristic1": {
        "UUID": GLib.Variant("s", BASE % "ffe1"), "Service": GLib.Variant("o", GATT)}},
}
profiles = {}
searching = set()
drops = 1  # The first connection attempt fails, as real ones sometimes do.


def log(text):
    with open(sys.argv[2], "a", encoding="utf-8") as f:
        f.write(text + "\n")


def advertise():
    """A strip is only heard while someone searches and nobody is connected to it."""
    for path in (STRIP, OTHER):
        d = objects[path]["org.bluez.Device1"]
        d.pop("RSSI", None)
        if searching and not d["Connected"].get_boolean():
            d["RSSI"] = GLib.Variant("n", -58)


def fail(invocation, name):
    invocation.return_dbus_error("org.bluez.Error." + name, name)


def answer(phone):
    """The phone's end of the serial channel: the same state for every request."""
    body = b'{"power":true}'
    while request := phone.recv(4096):
        log("phone: " + request.split(b"\r\n")[0].decode())
        phone.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: %d\r\n\r\n%s" % (len(body), body))
    log("phone: closed")


def connect_phone(bus, sender, uuid, invocation):
    path = profiles.get((sender, uuid))
    if uuid != SERVICE or not path:
        return fail(invocation, "NotAvailable")
    ours, theirs = socket.socketpair()
    threading.Thread(target=answer, args=(ours,), daemon=True).start()
    files = Gio.UnixFDList.new()
    index = files.append(theirs.fileno())
    theirs.close()
    bus.call_with_unix_fd_list(
        sender, path, "org.bluez.Profile1", "NewConnection",
        GLib.Variant("(oha{sv})", (PHONE, index, {})), None, Gio.DBusCallFlags.NONE, 5000, files,
        None, lambda b, r: (b.call_with_unix_fd_list_finish(r), invocation.return_value(None)))


def called(bus, sender, path, interface, method, arguments, invocation):
    global drops
    values = arguments.unpack()
    if method == "GetManagedObjects":
        return invocation.return_value(GLib.Variant("(a{oa{sa{sv}}})", (objects,)))
    if method == "Get":
        return invocation.return_value(
            GLib.Variant("(v)", (objects[path][values[0]][values[1]],)))
    if method == "StartDiscovery":
        if sender in searching:
            return fail(invocation, "InProgress")
        searching.add(sender)
    elif method == "StopDiscovery":
        searching.discard(sender)
    elif method == "RegisterProfile":
        profiles[(sender, values[1])] = values[0]
    elif method == "ConnectProfile":
        return connect_phone(bus, sender, values[0], invocation)
    elif method == "Connect":
        if searching:
            log("connecting during a search")
        if drops:
            drops -= 1
            return fail(invocation, "Failed")
        for key in ("Connected", "ServicesResolved"):
            objects[path]["org.bluez.Device1"][key] = GLib.Variant("b", True)
        log("connected")
    elif method == "Disconnect":
        if objects[path]["org.bluez.Device1"]["Connected"].get_boolean():
            log("disconnected")
        for key in ("Connected", "ServicesResolved"):
            objects[path]["org.bluez.Device1"][key] = GLib.Variant("b", False)
    elif method == "WriteValue":
        if not objects[STRIP]["org.bluez.Device1"]["Connected"].get_boolean():
            return fail(invocation, "Failed")
        log(("" if values[1].get("type") == "command" else "request ") + bytes(values[0]).hex())
    advertise()
    invocation.return_value(None)


def left(bus, sender, path, interface, signal, arguments):
    name, _, owner = arguments.unpack()
    if not owner and name in searching:
        searching.discard(name)
        advertise()


config = """<busconfig><type>system</type><listen>unix:path=%s</listen><auth>EXTERNAL</auth>
<policy context="default"><allow user="*"/><allow own="*"/><allow send_type="method_call"/>
<allow send_destination="*"/><allow eavesdrop="true"/></policy></busconfig>""" % sys.argv[1]
with open(sys.argv[1] + ".conf", "w", encoding="utf-8") as f:
    f.write(config)
daemon = subprocess.Popen(
    ["dbus-daemon", "--config-file=" + sys.argv[1] + ".conf", "--nofork", "--print-address"],
    stdout=subprocess.PIPE)
address = daemon.stdout.readline().decode().strip()
connection = Gio.DBusConnection.new_for_address_sync(
    address, Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT
    | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, None, None)
node = Gio.DBusNodeInfo.new_for_xml(XML)
places = {"/": ["org.freedesktop.DBus.ObjectManager"], "/org/bluez": ["org.bluez.ProfileManager1"],
          ADAPTER: ["org.bluez.Adapter1"], WRITE: ["org.bluez.GattCharacteristic1"]}
for d in (STRIP, OTHER, PHONE):
    places[d] = ["org.bluez.Device1", "org.freedesktop.DBus.Properties"]
for path, interfaces in places.items():
    for i in interfaces:
        connection.register_object(path, node.lookup_interface(i), called, None, None)
connection.signal_subscribe("org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged",
                            None, None, Gio.DBusSignalFlags.NONE, left)
Gio.bus_own_name_on_connection(connection, "org.bluez", Gio.BusNameOwnerFlags.NONE,
                               lambda *_: log("ready"), None)
GLib.MainLoop().run()
