package com.lupbyte.ledbridge;

import java.util.ArrayList;
import java.util.Iterator;
import java.util.List;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * What the light should do. Null means "unknown" in the current state and "leave alone" in a
 * change. The controller cannot be read back, so the state is whatever was last sent.
 */
final class LedState {
    Boolean power;
    Integer color, effect, brightness, speed;

    LedState copy() {
        LedState s = new LedState();
        s.power = power;
        s.color = color;
        s.effect = effect;
        s.brightness = brightness;
        s.speed = speed;
        return s;
    }
    boolean isEmpty() {
        return power == null && color == null && effect == null && brightness == null &&
            speed == null;
    }
    void merge(LedState newer) {
        if (newer.power != null)
            power = newer.power;
        else if (Boolean.FALSE.equals(power) && (newer.color != null || newer.effect != null))
            power = true;
        if (newer.color != null) {
            color = newer.color;
            effect = null;
        }
        if (newer.effect != null) {
            effect = newer.effect;
            color = null;
        }
        if (newer.brightness != null)
            brightness = newer.brightness;
        if (newer.speed != null)
            speed = newer.speed;
    }

    /** Choosing a color or effect also switches the light on unless the change says otherwise. */
    LedState resolvedAgainst(LedState current) {
        LedState s = copy();
        if (power == null && (color != null || effect != null) &&
            !Boolean.TRUE.equals(current.power))
            s.power = true;
        return s;
    }
    List<byte[]> commands(LedProtocol.Family family) {
        List<byte[]> out = new ArrayList<>();
        if (Boolean.TRUE.equals(power))
            out.add(family.power(true));
        if (color != null)
            out.add(family.color(color));
        if (effect != null)
            out.add(family.effectCommand(effect));
        if (brightness != null)
            out.add(family.brightness(brightness));
        if (speed != null)
            out.add(family.speed(speed));
        if (Boolean.FALSE.equals(power))
            out.add(family.power(false));
        return out;
    }

    static int parseColor(String text) {
        if (!text.matches("#[0-9A-Fa-f]{6}"))
            throw new IllegalArgumentException("color must look like #ff8800");
        return Integer.parseInt(text.substring(1), 16);
    }
    static String formatColor(int rgb) {
        return "#" + Integer.toHexString(0x1000000 | (rgb & 0xffffff)).substring(1);
    }
    private static int integer(String name, Object value, int low, int high) {
        if (!(value instanceof Integer) || (Integer)value < low || (Integer)value > high)
            throw new IllegalArgumentException(name + " must be a whole number from " + low +
                                               " to " + high);
        return (Integer)value;
    }
    static LedState parse(JSONObject json, LedProtocol.Family family) {
        LedState s = new LedState();
        for (Iterator<String> keys = json.keys(); keys.hasNext();) {
            String key = keys.next();
            Object value = json.opt(key);
            switch (key) {
            case "power":
                if (!(value instanceof Boolean))
                    throw new IllegalArgumentException("power must be true or false");
                s.power = (Boolean)value;
                break;
            case "color":
                if (!(value instanceof String))
                    throw new IllegalArgumentException("color must look like #ff8800");
                if (!family.hasColor())
                    throw new IllegalArgumentException("This strip has no colors");
                s.color = parseColor((String)value);
                break;
            case "effect":
                s.effect = integer(key, value, 0, 255);
                if (family.effect(s.effect) == null)
                    throw new IllegalArgumentException("Unknown effect; see /v1/effects");
                break;
            case "brightness":
                s.brightness = integer(key, value, 0, 100);
                break;
            case "speed":
                s.speed = integer(key, value, 0, 100);
                break;
            default:
                throw new IllegalArgumentException("Unknown field: " + key);
            }
        }
        if (s.color != null && s.effect != null)
            throw new IllegalArgumentException("Send either color or effect, not both");
        if (s.isEmpty())
            throw new IllegalArgumentException("Nothing to change");
        return s;
    }
    private static Object orNull(Object value) { return value == null ? JSONObject.NULL : value; }
    JSONObject toJson() throws JSONException {
        return new JSONObject()
            .put("power", orNull(power))
            .put("color", color == null ? JSONObject.NULL : formatColor(color))
            .put("effect", orNull(effect))
            .put("brightness", orNull(brightness))
            .put("speed", orNull(speed));
    }
}
