package com.lupbyte.ledbridge;

import java.io.IOException;
import java.net.*;
import java.nio.charset.StandardCharsets;
import java.util.*;
import org.json.JSONObject;

/** Decides which peers count as local, and answers clients looking for this phone. */
final class Lan implements AutoCloseable {
    static final int API_PORT = 43330, DISCOVERY_PORT = 53329;

    private static int bits(InetAddress a) {
        byte[] b = a.getAddress();
        return ((b[0] & 255) << 24) | ((b[1] & 255) << 16) | ((b[2] & 255) << 8) | (b[3] & 255);
    }
    static boolean isPrivate(InetAddress a) {
        if (!(a instanceof Inet4Address))
            return false;
        int ip = bits(a);
        return ip >>> 24 == 10 || ip >>> 20 == 0xac1 || ip >>> 16 == 0xc0a8;
    }
    static boolean sameSubnet(InetAddress local, int prefix, InetAddress remote) {
        if (prefix < 1 || prefix > 32)
            return false;
        int mask = (int)(0xffffffffL << (32 - prefix));
        return (bits(local) & mask) == (bits(remote) & mask);
    }
    /** This phone's private IPv4 addresses on Wi-Fi, hotspot or cable; never mobile data or VPN. */
    static List<InterfaceAddress> addresses() throws SocketException {
        List<InterfaceAddress> out = new ArrayList<>();
        Enumeration<NetworkInterface> all = NetworkInterface.getNetworkInterfaces();
        while (all != null && all.hasMoreElements()) {
            NetworkInterface n = all.nextElement();
            if (!n.isUp() || n.isLoopback() || n.isPointToPoint())
                continue;
            for (InterfaceAddress a : n.getInterfaceAddresses())
                if (isPrivate(a.getAddress()) && a.getBroadcast() != null)
                    out.add(a);
        }
        return out;
    }
    /** Loopback is this phone itself, e.g. an automation app; it still needs a token. */
    static boolean allowed(InetAddress remote) throws SocketException {
        if (remote.isLoopbackAddress())
            return true;
        if (!isPrivate(remote))
            return false;
        for (InterfaceAddress a : addresses())
            if (sameSubnet(a.getAddress(), a.getNetworkPrefixLength(), remote))
                return true;
        return false;
    }

    private final DatagramSocket socket;
    private final byte[] reply;

    Lan(String name, String certificate) throws Exception {
        reply = new JSONObject()
                    .put("app", "LedBridge")
                    .put("version", 1)
                    .put("role", "bridge")
                    .put("name", name)
                    .put("port", API_PORT)
                    .put("certificate", certificate)
                    .toString()
                    .getBytes(StandardCharsets.UTF_8);
        socket = new DatagramSocket(null);
        socket.setReuseAddress(true);
        socket.bind(new InetSocketAddress(DISCOVERY_PORT));
        new Thread(this::answer, "led-discovery").start();
    }
    private void answer() {
        byte[] buffer = new byte[512];
        while (!socket.isClosed()) {
            try {
                DatagramPacket packet = new DatagramPacket(buffer, buffer.length);
                socket.receive(packet);
                JSONObject probe = new JSONObject(
                    new String(buffer, 0, packet.getLength(), StandardCharsets.UTF_8));
                if ("LedBridge".equals(probe.optString("app")) && probe.optInt("version") == 1 &&
                    "client".equals(probe.optString("role")) && allowed(packet.getAddress()))
                    socket.send(
                        new DatagramPacket(reply, reply.length, packet.getSocketAddress()));
            } catch (IOException | org.json.JSONException ignored) {
                // Someone else's packet, or close() was called.
            }
        }
    }
    @Override
    public void close() { socket.close(); }
}
