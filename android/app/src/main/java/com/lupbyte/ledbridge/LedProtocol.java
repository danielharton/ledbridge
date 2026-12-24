package com.lupbyte.ledbridge;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.*;
import org.json.*;

/**
 * Nine-byte commands of the controllers the original app knows. The families and their commands
 * come from protocol/data/families.json, which all LED Bridge apps share.
 */
final class LedProtocol {
    static final String DEFAULT_PASSWORD = "A1234567";
    static final UUID SERVICE = UUID.fromString("0000ffe0-0000-1000-8000-00805f9b34fb");
    static final UUID CHARACTERISTIC = UUID.fromString("0000ffe1-0000-1000-8000-00805f9b34fb");

    static final class Effect {
        final int id;
        final String english, romanian;
        Effect(int id, String english, String romanian) {
            this.id = id;
            this.english = english;
            this.romanian = romanian;
        }
        String name(Locale locale) {
            return locale.getLanguage().equals("ro") ? romanian : english;
        }
    }
    static final class Family {
        final List<Effect> effects;
        private final List<String> prefixes = new ArrayList<>();
        private final String power, color, brightness, speed, effect;

        Family(JSONObject json, Map<String, List<Effect>> effectLists) throws JSONException {
            JSONArray names = json.getJSONArray("prefixes");
            for (int i = 0; i < names.length(); i++)
                prefixes.add(names.getString(i));
            power = json.getString("power");
            brightness = json.getString("brightness");
            speed = json.getString("speed");
            color = json.isNull("color") ? null : json.getString("color");
            effect = json.isNull("effect") ? null : json.getString("effect");
            effects = json.isNull("effects") ? Collections.emptyList()
                                             : effectLists.get(json.getString("effects"));
        }
        boolean hasColor() { return color != null; }
        Effect effect(int id) {
            for (Effect e : effects)
                if (e.id == id)
                    return e;
            return null;
        }
        byte[] power(boolean on) { return fill(power, on ? 1 : 0); }
        byte[] brightness(int percent) { return fill(brightness, percent); }
        byte[] speed(int percent) { return fill(speed, percent); }
        byte[] effectCommand(int id) { return fill(effect, id); }
        byte[] color(int rgb) {
            return Crypto.unhex(color.replace("RR", hex(rgb >> 16))
                                    .replace("GG", hex(rgb >> 8))
                                    .replace("BB", hex(rgb)));
        }
        private static byte[] fill(String command, int value) {
            // DMX controllers also want the brightness on a scale of 32.
            return Crypto.unhex(
                command.replace("SS", hex(value * 32 / 100)).replace("NN", hex(value)));
        }
        private static String hex(int value) {
            return String.format(Locale.ROOT, "%02x", value & 255);
        }
    }

    private static final String NAME_PREFIX;
    private static final List<Family> FAMILIES = new ArrayList<>();
    static {
        try {
            JSONObject json = new JSONObject(resource("/families.json"));
            NAME_PREFIX = json.getString("namePrefix");
            Map<String, List<Effect>> lists = new HashMap<>();
            JSONObject effects = json.getJSONObject("effects");
            for (Iterator<String> it = effects.keys(); it.hasNext();) {
                String key = it.next();
                lists.put(key, expand(effects.getJSONArray(key)));
            }
            JSONArray families = json.getJSONArray("families");
            for (int i = 0; i < families.length(); i++)
                FAMILIES.add(new Family(families.getJSONObject(i), lists));
        } catch (IOException | JSONException e) {
            throw new IllegalStateException(e);
        }
    }
    private LedProtocol() {}

    static String resource(String path) throws IOException {
        try (InputStream in = LedProtocol.class.getResourceAsStream(path)) {
            if (in == null)
                throw new FileNotFoundException(path);
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buffer = new byte[4096];
            for (int n; (n = in.read(buffer)) > 0;)
                out.write(buffer, 0, n);
            return new String(out.toByteArray(), StandardCharsets.UTF_8);
        }
    }
    private static List<Effect> expand(JSONArray ranges) throws JSONException {
        List<Effect> out = new ArrayList<>();
        for (int i = 0; i < ranges.length(); i++) {
            JSONObject r = ranges.getJSONObject(i);
            for (int id = r.getInt("from"); id <= r.getInt("to"); id++)
                out.add(new Effect(id, r.getString("en").replace("#", "" + id),
                                   r.getString("ro").replace("#", "" + id)));
        }
        return out;
    }

    /** Whether the original app would list a device with this name. */
    static boolean accepted(String name) { return name != null && name.startsWith(NAME_PREFIX); }
    /** Null for controllers whose commands are not known. The most specific prefixes come first. */
    static Family family(String name) {
        if (name != null)
            for (Family f : FAMILIES)
                for (String prefix : f.prefixes)
                    if (name.startsWith(prefix))
                        return f;
        return null;
    }
    static boolean validPassword(String password) {
        return password != null && password.matches("[0-9A-Fa-f]{8}");
    }

    /** Sent once per connection: the controller's password plus the clock for its own timers. */
    static byte[] login(String password, Calendar now) {
        int day = now.get(Calendar.DAY_OF_WEEK);
        int isoDay = day == Calendar.SUNDAY ? 7 : day - 1;
        byte[] out = Crypto.unhex("2a02" + password.toLowerCase(Locale.ROOT) + "0000af");
        out[6] = (byte)(isoDay << 5 | now.get(Calendar.HOUR_OF_DAY));
        out[7] = (byte)now.get(Calendar.MINUTE);
        return out;
    }
    static boolean passwordRejected(byte[] reply) {
        return reply != null && reply.length >= 3 && reply[0] == 0x2a && reply[1] == 0x05 &&
            reply[2] == 0x01;
    }
}
