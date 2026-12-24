package com.lupbyte.ledbridge;

import static org.junit.Assert.*;

import java.io.*;
import java.net.InetAddress;
import java.nio.charset.StandardCharsets;
import java.util.*;
import java.util.concurrent.*;
import org.json.*;
import org.junit.Test;

public class CoreTest {
    private static String hex(byte[] b) { return Crypto.hex(b); }
    private static LedState color(int rgb) {
        LedState s = new LedState();
        s.color = rgb;
        return s;
    }

    private static final LedProtocol.Family BLE = LedProtocol.family("LEDBLE-01-ABCD");

    /** vectors.json is also what the other LED Bridge apps are tested against. */
    @Test public void commandsMatchTheOriginalApp() throws Exception {
        JSONObject vectors = new JSONObject(LedProtocol.resource("/vectors.json"));
        int rgb = LedState.parseColor(vectors.getString("color"));
        JSONArray families = vectors.getJSONArray("families");
        assertTrue(families.length() > 10);
        for (int i = 0; i < families.length(); i++) {
            JSONObject v = families.getJSONObject(i);
            String name = v.getString("name");
            LedProtocol.Family f = LedProtocol.family(name);
            assertTrue(name, LedProtocol.accepted(name));
            assertEquals(name, v.getString("powerOn"), hex(f.power(true)));
            assertEquals(name, v.getString("brightness60"), hex(f.brightness(60)));
            assertEquals(name, v.getString("speed100"), hex(f.speed(100)));
            assertEquals(name, v.isNull("color"), !f.hasColor());
            if (f.hasColor())
                assertEquals(name, v.getString("color"), hex(f.color(rgb)));
            assertEquals(name, v.getInt("effects"), f.effects.size());
            if (!f.effects.isEmpty())
                assertEquals(name, v.getString("firstEffect"),
                             hex(f.effectCommand(f.effects.get(0).id)));
        }
        JSONArray unsupported = vectors.getJSONArray("unsupported");
        for (int i = 0; i < unsupported.length(); i++) {
            assertTrue(LedProtocol.accepted(unsupported.getString(i)));
            assertNull(LedProtocol.family(unsupported.getString(i)));
        }
        JSONArray ignored = vectors.getJSONArray("ignored");
        for (int i = 0; i < ignored.length(); i++)
            assertFalse(LedProtocol.accepted(ignored.getString(i)));
        assertEquals("7eff040000ffff00ef", hex(BLE.power(false)));
    }
    @Test public void effectsHaveNamesInBothLanguages() {
        assertEquals("Red fade", BLE.effect(139).name(Locale.ENGLISH));
        assertEquals("Pulsație roșie", BLE.effect(139).name(new Locale("ro")));
        assertNull(BLE.effect(158));
        assertEquals("Program 7", LedProtocol.family("LEDDMX-00-1").effect(7).english);
    }
    private static String rejected(String body, String strip) throws JSONException {
        try {
            LedState.parse(new JSONObject(body), LedProtocol.family(strip));
            return null;
        } catch (IllegalArgumentException e) {
            return e.getMessage();
        }
    }
    @Test public void changesAreCheckedAgainstTheStrip() throws Exception {
        assertNull(rejected("{\"color\":\"#ff0000\"}", "LEDBLE-01-1"));
        assertNotNull(rejected("{\"color\":\"#ff0000\"}", "LEDSUN-1"));
        assertNull(rejected("{\"effect\":157}", "LEDBLE-01-1"));
        assertNotNull(rejected("{\"effect\":158}", "LEDBLE-01-1"));
        assertNull(rejected("{\"effect\":255}", "LEDDMX-00-1"));
        assertNotNull(rejected("{\"effect\":1}", "LEDSMART-1"));
    }
    @Test public void loginCarriesPasswordAndClock() {
        Calendar c = new GregorianCalendar(2026, Calendar.DECEMBER, 23, 21, 5); // Wednesday
        assertEquals("2a02a1234567" + "7505af", hex(LedProtocol.login("A1234567", c)));
        c.set(2026, Calendar.DECEMBER, 27, 0, 0); // Sunday is day 7
        assertEquals("2a02a1234567" + "e000af", hex(LedProtocol.login("a1234567", c)));
        assertTrue(LedProtocol.passwordRejected(new byte[] {0x2a, 5, 1}));
        assertFalse(LedProtocol.passwordRejected(new byte[] {0x2a, 5, 2}));
        assertFalse(LedProtocol.passwordRejected(new byte[0]));
        assertFalse(LedProtocol.validPassword("A123456"));
    }
    @Test public void choosingAColorTurnsTheLightOn() {
        LedState off = new LedState();
        off.power = false;
        assertEquals(2, color(1).resolvedAgainst(off).commands(BLE).size());
        LedState on = new LedState();
        on.power = true;
        assertEquals(1, color(1).resolvedAgainst(on).commands(BLE).size());

        LedState pending = new LedState();
        pending.power = false;
        pending.merge(color(1));
        assertEquals(Boolean.TRUE, pending.power);
        LedState effect = new LedState();
        effect.effect = 140;
        pending.merge(effect);
        assertNull(pending.color);
    }
    @Test public void queueMergesChangesWhileTheRadioIsBusy() throws Exception {
        List<String> sent = Collections.synchronizedList(new ArrayList<>());
        CountDownLatch busy = new CountDownLatch(1), release = new CountDownLatch(1);
        try (CommandQueue queue = new CommandQueue(command -> {
                 busy.countDown();
                 try {
                     release.await();
                 } catch (InterruptedException e) {
                     throw new IOException(e);
                 }
                 sent.add(hex(command));
             }, () -> BLE, state -> {}, 0)) {
            CommandQueue.Batch first = queue.submit(color(1));
            assertTrue(busy.await(5, TimeUnit.SECONDS));
            CommandQueue.Batch last = null;
            for (int i = 2; i <= 200; i++)
                last = queue.submit(color(i));
            release.countDown();
            first.await(5000);
            last.await(5000);
            assertEquals(Arrays.asList(hex(BLE.power(true)), hex(BLE.color(1)),
                                       hex(BLE.color(200))), sent);
            assertEquals(Integer.valueOf(200), queue.state().color);
        }
    }
    @Test public void failedWritesAreReportedAndDoNotChangeTheState() throws Exception {
        try (CommandQueue queue = new CommandQueue(
                 command -> { throw new IOException("no strip"); }, () -> BLE, state -> {}, 0)) {
            try {
                queue.submit(color(1)).await(5000);
                fail();
            } catch (IOException e) {
                assertEquals("no strip", e.getMessage());
            }
            assertTrue(queue.state().isEmpty());
        }
    }
    @Test public void closingReleasesWaitingCallers() throws Exception {
        CountDownLatch busy = new CountDownLatch(1);
        CommandQueue queue = new CommandQueue(command -> {
            busy.countDown();
            try {
                Thread.sleep(60000);
            } catch (InterruptedException e) {
                throw new IOException("stopped");
            }
        }, () -> BLE, state -> {}, 0);
        CommandQueue.Batch batch = queue.submit(color(1));
        assertTrue(busy.await(5, TimeUnit.SECONDS));
        CommandQueue.Batch waiting = queue.submit(color(2));
        queue.close();
        for (CommandQueue.Batch b : new CommandQueue.Batch[] {batch, waiting})
            try {
                b.await(5000);
                fail();
            } catch (IOException e) {
                assertFalse(e.getMessage().contains("in time"));
            }
        try {
            queue.submit(color(3));
            fail();
        } catch (IOException expected) {
        }
    }

    private static String talk(String input) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        Http.serve(new ByteArrayInputStream(input.getBytes(StandardCharsets.UTF_8)), out,
                   new Http.Handler() {
                       @Override public Http.Response handle(Http.Request r) {
                           return new Http.Response(200, r.method + r.path + r.query + r.body);
                       }
                       @Override public Http.Response failure(int status, String message) {
                           return new Http.Response(status, message);
                       }
                   });
        return out.toString("UTF-8");
    }
    private static int count(String text, String part) {
        return text.split(java.util.regex.Pattern.quote(part), -1).length - 1;
    }
    @Test public void httpKeepsTheConnectionOpenBetweenRequests() throws Exception {
        String two = talk("GET /a?x=1 HTTP/1.1\r\n\r\nPOST /b HTTP/1.1\r\nContent-Length: 2\r\n\r\nhi");
        assertEquals(2, count(two, "HTTP/1.1 200 OK"));
        assertTrue(two.contains("GET/a{x=1}"));
        assertTrue(two.endsWith("POST/b{}hi"));
        assertEquals(1, count(talk("GET /a HTTP/1.1\r\nConnection: close\r\n\r\nGET /b HTTP/1.1\r\n\r\n"),
                              "HTTP/1.1 200"));
    }
    @Test public void httpRejectsBadInput() throws Exception {
        assertTrue(talk("hello\r\n\r\n").startsWith("HTTP/1.1 400"));
        assertTrue(talk("POST / HTTP/1.1\r\nContent-Length: 5000\r\n\r\n").startsWith("HTTP/1.1 413"));
        assertTrue(talk("POST / HTTP/1.1\r\nContent-Length: -1\r\n\r\n").startsWith("HTTP/1.1 400"));
        assertTrue(talk("POST / HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\n").startsWith("HTTP/1.1 400"));
        assertTrue(talk("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n").startsWith("HTTP/1.1 411"));
        char[] big = new char[9000];
        Arrays.fill(big, 'a');
        assertTrue(talk("GET /" + new String(big) + " HTTP/1.1\r\n\r\n").startsWith("HTTP/1.1 431"));
        assertEquals("", talk(""));
    }
    @Test public void onlyPrivateAddressesOnTheSameSubnetAreLocal() throws Exception {
        for (String ip : new String[] {"10.1.2.3", "172.16.0.1", "172.31.0.1", "192.168.43.7"})
            assertTrue(ip, Lan.isPrivate(InetAddress.getByName(ip)));
        for (String ip : new String[] {"8.8.8.8", "172.32.0.1", "192.169.0.1", "100.64.0.1", "::1"})
            assertFalse(ip, Lan.isPrivate(InetAddress.getByName(ip)));
        InetAddress phone = InetAddress.getByName("192.168.1.20");
        assertTrue(Lan.sameSubnet(phone, 24, InetAddress.getByName("192.168.1.9")));
        assertFalse(Lan.sameSubnet(phone, 24, InetAddress.getByName("192.168.2.9")));
    }
    /** The same values are checked by the Windows client's tests. */
    @Test public void proofMatchesTheClient() throws Exception {
        String token = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
        String proof = Crypto.proof(Crypto.tokenHash(token), "0123456789abcdef0123456789abcdef",
                                    "ffeeddccbbaa99887766554433221100",
                                    "aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11");
        assertEquals("f275ac2092e87fd58107e0b54dcea33ba0695857e2bc01d18b5ef38d96f6dcdb", proof);
    }
}
