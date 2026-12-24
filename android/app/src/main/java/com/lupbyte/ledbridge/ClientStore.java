package com.lupbyte.ledbridge;

import android.content.Context;
import android.content.SharedPreferences;
import java.security.MessageDigest;
import java.util.*;
import org.json.*;

/** Devices allowed to use the API. Tokens are 256 random bits; only their hashes are kept. */
final class ClientStore {
    static final class Client {
        final String id, name, tokenHash;
        Client(String id, String name, String tokenHash) {
            this.id = id;
            this.name = name;
            this.tokenHash = tokenHash;
        }
    }
    private final SharedPreferences preferences;
    private final List<Client> clients = new ArrayList<>();

    ClientStore(Context context) throws JSONException {
        preferences = context.getSharedPreferences("clients", Context.MODE_PRIVATE);
        JSONArray all = new JSONArray(preferences.getString("clients", "[]"));
        for (int i = 0; i < all.length(); i++) {
            JSONObject c = all.getJSONObject(i);
            clients.add(new Client(c.getString("id"), c.getString("name"), c.getString("hash")));
        }
    }
    synchronized List<Client> all() { return new ArrayList<>(clients); }
    synchronized Client find(String id) {
        for (Client c : clients)
            if (c.id.equals(id))
                return c;
        return null;
    }
    synchronized Client authenticate(String token) throws Exception {
        byte[] hash = Crypto.unhex(Crypto.tokenHash(token));
        Client match = null;
        for (Client c : clients)
            if (MessageDigest.isEqual(hash, Crypto.unhex(c.tokenHash)))
                match = c;
        return match;
    }
    synchronized void add(String id, String name, String token) throws Exception {
        Client added = new Client(id, name, Crypto.tokenHash(token));
        List<Client> updated = new ArrayList<>(clients);
        for (Iterator<Client> it = updated.iterator(); it.hasNext();)
            if (it.next().id.equals(id))
                it.remove();
        updated.add(added);
        save(updated);
    }
    synchronized void remove(String id) throws Exception {
        List<Client> updated = new ArrayList<>();
        for (Client c : clients)
            if (!c.id.equals(id))
                updated.add(c);
        save(updated);
    }
    private void save(List<Client> updated) throws Exception {
        JSONArray all = new JSONArray();
        for (Client c : updated)
            all.put(new JSONObject().put("id", c.id).put("name", c.name).put("hash", c.tokenHash));
        if (!preferences.edit().putString("clients", all.toString()).commit())
            throw new java.io.IOException("Cannot save the list of devices");
        clients.clear();
        clients.addAll(updated);
    }

    /** A computer's pairing QR: who it is and the token it generated for itself. */
    static JSONObject parsePairing(String text) throws Exception {
        try {
            JSONObject p = new JSONObject(text);
            String name = p.getString("name").trim();
            if ("LedBridge".equals(p.getString("app")) && p.getInt("version") == 1 &&
                p.getString("id").matches("[0-9a-f]{32}") &&
                p.getString("token").matches("[0-9a-f]{64}") && !name.isEmpty() &&
                name.length() <= 64)
                return p;
        } catch (JSONException ignored) {
        }
        throw new java.io.IOException("That is not an LED Bridge pairing code");
    }
}
