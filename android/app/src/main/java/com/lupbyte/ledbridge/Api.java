package com.lupbyte.ledbridge;

import java.io.IOException;
import org.json.*;

/** The API itself, identical over LAN and Bluetooth. Documented in API.md. */
final class Api implements Http.Handler {
    interface Light {
        String name();
        LedProtocol.Family family();
        LedController.Status status();
        LedState state();
        CommandQueue.Batch submit(LedState change) throws IOException;
    }
    private static final long APPLY_TIMEOUT_MS = 5000;

    private final String phone, certificate;
    private final ClientStore clients;
    private final Light light;

    Api(String phone, String certificate, ClientStore clients, Light light) {
        this.phone = phone;
        this.certificate = certificate;
        this.clients = clients;
        this.light = light;
    }

    @Override
    public Http.Response failure(int status, String message) {
        return new Http.Response(status, "{\"error\":" + JSONObject.quote(message) + "}");
    }
    @Override
    public Http.Response handle(Http.Request request) {
        try {
            if (request.path.equals("/v1/hello"))
                return only("GET", request) ? hello(request) : wrongMethod("GET");
            String header = request.headers.get("authorization");
            if (header == null || !header.regionMatches(true, 0, "Bearer ", 0, 7) ||
                clients.authenticate(header.substring(7).trim()) == null)
                return failure(401, "Unknown or missing token");
            switch (request.path) {
            case "/v1/state":
                if (only("GET", request))
                    return ok(state());
                return only("POST", request) ? change(request) : wrongMethod("GET or POST");
            case "/v1/effects":
                return only("GET", request) ? ok(effects()) : wrongMethod("GET");
            default:
                return failure(404, "No such endpoint");
            }
        } catch (Exception e) {
            return failure(500, "Internal error: " + e.getClass().getSimpleName());
        }
    }

    private static boolean only(String method, Http.Request r) { return r.method.equals(method); }
    private Http.Response wrongMethod(String allowed) { return failure(405, "Use " + allowed); }
    private static Http.Response ok(JSONObject json) {
        return new Http.Response(200, json.toString());
    }

    private Http.Response hello(Http.Request request) throws Exception {
        String id = request.query.get("client"), nonce = request.query.get("nonce");
        JSONObject out = new JSONObject().put("app", "LedBridge").put("version", 1);
        if (id == null && nonce == null)
            return ok(out);
        if (id == null || nonce == null || !nonce.matches("[0-9a-f]{32,64}"))
            return failure(400, "Send both client and nonce, the nonce as 32-64 hex digits");
        ClientStore.Client client = clients.find(id);
        if (client == null)
            return failure(404, "This device is not paired");
        return ok(out.put("name", phone)
                      .put("certificate", certificate)
                      .put("proof", Crypto.proof(client.tokenHash, id, nonce, certificate)));
    }
    private JSONObject state() throws JSONException {
        LedController.Status s = light.status();
        return light.state()
            .toJson()
            .put("strip", light.name() == null ? JSONObject.NULL : light.name())
            .put("connected", s == LedController.Status.READY ||
                                  s == LedController.Status.WRONG_PASSWORD)
            .put("status", s.name().toLowerCase(java.util.Locale.ROOT));
    }
    private JSONObject effects() throws JSONException {
        JSONArray all = new JSONArray();
        LedProtocol.Family family = light.family();
        if (family != null)
            for (LedProtocol.Effect e : family.effects)
                all.put(new JSONObject().put("id", e.id).put("name", e.english));
        return new JSONObject().put("effects", all);
    }
    private Http.Response change(Http.Request request) throws Exception {
        LedProtocol.Family family = light.family();
        if (family == null)
            return failure(503, "No strip is chosen in the app");
        LedState change;
        try {
            change = LedState.parse(new JSONObject(request.body), family);
        } catch (JSONException e) {
            return failure(400, "The body must be a JSON object");
        } catch (IllegalArgumentException e) {
            return failure(400, e.getMessage());
        }
        try {
            light.submit(change).await(APPLY_TIMEOUT_MS);
        } catch (LedController.NotConnected e) {
            return failure(503, e.getMessage());
        } catch (IOException e) {
            return failure(504, e.getMessage());
        }
        return ok(state());
    }
}
