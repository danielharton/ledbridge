#pragma once
#include "Protocol.h"
#include <functional>
#include <map>

namespace http {
/// Bytes in both directions, decrypted.
class Stream {
  public:
    virtual ~Stream() = default;
    /// Empty once the peer has hung up.
    virtual std::string read() = 0;
    virtual void write(const std::string &data) = 0;
};
struct Request {
    std::string method, path, body;
    std::map<std::string, std::string> query, headers;
    bool keepAlive = true;
};
struct Answer {
    int status;
    Json body;
};
using Handler = std::function<Answer(const Request &)>;
struct Failure : std::runtime_error {
    int status;
    Failure(int httpStatus, const std::string &what)
        : std::runtime_error(what), status(httpStatus) {}
};
struct HungUp : std::runtime_error {
    HungUp() : std::runtime_error("The client went away") {}
};

inline const char *reason(int status) {
    switch (status) {
    case 200:
        return "OK";
    case 400:
        return "Bad Request";
    case 401:
        return "Unauthorized";
    case 404:
        return "Not Found";
    case 405:
        return "Method Not Allowed";
    case 411:
        return "Length Required";
    case 413:
        return "Content Too Large";
    case 431:
        return "Request Header Fields Too Large";
    case 503:
        return "Service Unavailable";
    case 504:
        return "Gateway Timeout";
    default:
        return "Internal Server Error";
    }
}
inline std::string trimmed(const std::string &s) {
    auto from = s.find_first_not_of(" \t"), to = s.find_last_not_of(" \t");
    return from == std::string::npos ? "" : s.substr(from, to - from + 1);
}

/// The small part of HTTP/1.1 the API needs, with the same limits as the phone's.
class Connection {
    static constexpr size_t MAX_HEAD = 8192, MAX_BODY = 4096;
    Stream &stream;
    std::string buffer;

    bool more() {
        auto data = stream.read();
        buffer += data;
        return !data.empty();
    }
    std::string line(size_t &budget) {
        size_t end;
        while ((end = buffer.find('\n')) == std::string::npos && buffer.size() <= budget)
            if (!more())
                throw HungUp();
        if (end == std::string::npos || end >= budget)
            throw Failure(431, "The request headers are too large");
        budget -= end + 1;
        auto text = buffer.substr(0, end);
        buffer.erase(0, end + 1);
        if (!text.empty() && text.back() == '\r')
            text.pop_back();
        return text;
    }
    Request read() {
        size_t budget = MAX_HEAD;
        Request r;
        auto first = line(budget);
        auto a = first.find(' '), b = first.rfind(' ');
        auto version = b == std::string::npos ? "" : first.substr(b + 1);
        if (a == std::string::npos || b <= a + 1 || first[a + 1] != '/' ||
            first.find(' ', a + 1) != b || (version != "HTTP/1.1" && version != "HTTP/1.0"))
            throw Failure(400, "Not an HTTP/1.1 request");
        r.method = first.substr(0, a);
        auto target = first.substr(a + 1, b - a - 1);
        auto question = target.find('?');
        r.path = target.substr(0, question);
        for (auto at = question; at != std::string::npos;) {
            auto next = target.find('&', at + 1);
            auto pair = target.substr(at + 1, next == std::string::npos ? next : next - at - 1);
            auto equals = pair.find('=');
            if (equals != std::string::npos && equals > 0)
                r.query[pair.substr(0, equals)] = pair.substr(equals + 1);
            at = next;
        }
        while (true) {
            auto header = line(budget);
            if (header.empty())
                break;
            auto colon = header.find(':');
            if (colon == std::string::npos || colon == 0)
                throw Failure(400, "Malformed header");
            auto name = protocol::lower(header.substr(0, colon));
            if (name == "content-length" && r.headers.count(name))
                throw Failure(400, "Repeated Content-Length");
            r.headers[name] = trimmed(header.substr(colon + 1));
        }
        if (r.headers.count("transfer-encoding"))
            throw Failure(411, "Send a Content-Length instead of a chunked body");
        if (r.headers.count("content-length")) {
            auto &text = r.headers["content-length"];
            if (text.empty() || text.size() > 9 ||
                text.find_first_not_of("0123456789") != std::string::npos)
                throw Failure(400, "Invalid Content-Length");
            size_t length = std::stoul(text);
            if (length > MAX_BODY)
                throw Failure(413, "The request body is too large");
            while (buffer.size() < length)
                if (!more())
                    throw HungUp();
            r.body = buffer.substr(0, length);
            buffer.erase(0, length);
        }
        r.keepAlive = version == "HTTP/1.1" && protocol::lower(r.headers["connection"]) != "close";
        return r;
    }
    void write(const Answer &answer, bool keepAlive) {
        auto body = answer.body.dump(-1, ' ', false, Json::error_handler_t::replace);
        stream.write("HTTP/1.1 " + std::to_string(answer.status) + " " + reason(answer.status) +
                     "\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n"
                     "Content-Length: " +
                     std::to_string(body.size()) +
                     "\r\nConnection: " + (keepAlive ? "keep-alive" : "close") + "\r\n\r\n" + body);
    }

  public:
    explicit Connection(Stream &s) : stream(s) {}
    /// Answers requests until the peer hangs up, asks to close, or sends something invalid.
    void serve(const Handler &handler) {
        while (true) {
            Request request;
            try {
                if (buffer.empty() && !more())
                    return;
                request = read();
            } catch (const Failure &e) {
                write({e.status, {{"error", e.what()}}}, false);
                return;
            }
            write(handler(request), request.keepAlive);
            if (!request.keepAlive)
                return;
        }
    }
};
} // namespace http
