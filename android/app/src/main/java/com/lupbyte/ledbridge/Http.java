package com.lupbyte.ledbridge;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.*;

/** The small part of HTTP/1.1 the API needs, over any stream: a TLS socket or Bluetooth. */
final class Http {
    static final class Request {
        String method, path;
        final Map<String, String> query = new HashMap<>(), headers = new HashMap<>();
        String body = "";
        boolean keepAlive;
    }
    static final class Response {
        final int status;
        final String json;
        Response(int status, String json) {
            this.status = status;
            this.json = json;
        }
    }
    static final class Failure extends Exception {
        final int status;
        Failure(int status, String message) {
            super(message);
            this.status = status;
        }
    }
    interface Handler {
        Response handle(Request request);
        Response failure(int status, String message);
    }

    private static final int MAX_HEAD = 8192, MAX_BODY = 4096;

    private Http() {}

    /** Answers requests until the peer hangs up, asks to close, or sends something invalid. */
    static void serve(InputStream input, OutputStream output, Handler handler) throws IOException {
        InputStream in = new BufferedInputStream(input);
        while (true) {
            Request request;
            try {
                request = read(in);
            } catch (Failure e) {
                write(output, handler.failure(e.status, e.getMessage()), false);
                return;
            }
            if (request == null)
                return;
            write(output, handler.handle(request), request.keepAlive);
            if (!request.keepAlive)
                return;
        }
    }

    static Request read(InputStream in) throws IOException, Failure {
        int[] budget = {MAX_HEAD};
        String first = line(in, budget);
        if (first == null)
            return null;
        String[] parts = first.split(" ", -1);
        if (parts.length != 3 || !parts[1].startsWith("/") || !parts[2].matches("HTTP/1\\.[01]"))
            throw new Failure(400, "Not an HTTP/1.1 request");
        Request r = new Request();
        r.method = parts[0];
        int q = parts[1].indexOf('?');
        r.path = q < 0 ? parts[1] : parts[1].substring(0, q);
        if (q >= 0)
            for (String pair : parts[1].substring(q + 1).split("&")) {
                int eq = pair.indexOf('=');
                if (eq > 0)
                    r.query.put(pair.substring(0, eq), pair.substring(eq + 1));
            }
        while (true) {
            String header = line(in, budget);
            if (header == null)
                throw new EOFException();
            if (header.isEmpty())
                break;
            int colon = header.indexOf(':');
            if (colon < 1)
                throw new Failure(400, "Malformed header");
            String name = header.substring(0, colon).toLowerCase(Locale.ROOT);
            if (r.headers.put(name, header.substring(colon + 1).trim()) != null &&
                name.equals("content-length"))
                throw new Failure(400, "Repeated Content-Length");
        }
        if (r.headers.containsKey("transfer-encoding"))
            throw new Failure(411, "Send a Content-Length instead of a chunked body");
        String length = r.headers.get("content-length");
        if (length != null) {
            if (!length.matches("[0-9]{1,9}"))
                throw new Failure(400, "Invalid Content-Length");
            int n = Integer.parseInt(length);
            if (n > MAX_BODY)
                throw new Failure(413, "The request body is too large");
            byte[] body = new byte[n];
            new DataInputStream(in).readFully(body);
            r.body = new String(body, StandardCharsets.UTF_8);
        }
        String connection = r.headers.get("connection");
        r.keepAlive = parts[2].equals("HTTP/1.1") && !"close".equalsIgnoreCase(connection);
        return r;
    }
    private static String line(InputStream in, int[] budget) throws IOException, Failure {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        while (true) {
            int c = in.read();
            if (c < 0) {
                if (out.size() == 0)
                    return null;
                throw new EOFException();
            }
            if (--budget[0] < 0)
                throw new Failure(431, "The request headers are too large");
            if (c == '\n')
                break;
            out.write(c);
        }
        String text = out.toString("ISO-8859-1");
        return text.endsWith("\r") ? text.substring(0, text.length() - 1) : text;
    }

    private static void write(OutputStream out, Response r, boolean keepAlive) throws IOException {
        byte[] body = r.json.getBytes(StandardCharsets.UTF_8);
        String head = "HTTP/1.1 " + r.status + " " + reason(r.status) +
            "\r\nContent-Type: application/json\r\nCache-Control: no-store\r\nContent-Length: " +
            body.length + "\r\nConnection: " + (keepAlive ? "keep-alive" : "close") + "\r\n\r\n";
        ByteArrayOutputStream all = new ByteArrayOutputStream();
        all.write(head.getBytes(StandardCharsets.US_ASCII));
        all.write(body);
        out.write(all.toByteArray());
        out.flush();
    }
    private static String reason(int status) {
        switch (status) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 411: return "Length Required";
        case 413: return "Content Too Large";
        case 431: return "Request Header Fields Too Large";
        case 503: return "Service Unavailable";
        case 504: return "Gateway Timeout";
        default: return "Internal Server Error";
        }
    }
}
