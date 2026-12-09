// EUM Emulator - QMP protocol logic (transport independent).
// SPDX-License-Identifier: Apache-2.0
#include "eum/qmp.hpp"

#include <cstdio>

namespace eum {
namespace {

std::string trim_ws(const std::string& s) {
    std::size_t b = 0;
    std::size_t e = s.size();
    auto ws = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (b < e && ws(s[b])) ++b;
    while (e > b && ws(s[e - 1])) --e;
    return s.substr(b, e - b);
}

}  // namespace

bool QmpClient::handshake(std::string* error) {
    std::string line;
    if (!transport_.read_line(&line, 5000, error)) {
        if (error && error->empty()) *error = "no QMP greeting (is QEMU still starting?)";
        return false;
    }

    const auto greeting = json::parse(line);
    if (!greeting.ok || !greeting.value.contains("QMP")) {
        if (error) *error = "unexpected greeting: " + trim_ws(line).substr(0, 200);
        return false;
    }

    const QmpReply caps = execute("qmp_capabilities");
    if (!caps.ok) {
        if (error) *error = caps.error().empty() ? "qmp_capabilities failed" : caps.error();
        return false;
    }
    negotiated_ = true;
    return true;
}

QmpReply QmpClient::read_reply(long long want_id, std::string* error) {
    QmpReply reply;

    for (;;) {
        std::string line;
        if (!transport_.read_line(&line, timeout_ms_, error)) {
            return reply;
        }
        reply.raw = trim_ws(line);
        if (reply.raw.empty()) continue;

        auto parsed = json::parse(reply.raw);
        if (!parsed.ok) {
            if (error) *error = "malformed QMP JSON: " + reply.raw.substr(0, 200);
            return reply;
        }

        if (parsed.value.contains("event")) {
            // Asynchronous event: keep it, keep waiting for our reply.
            events_.push_back(parsed.value);
            continue;
        }

        if (parsed.value.contains("id")) {
            const int id = parsed.value.at("id").as_int(-1);
            if (id != static_cast<int>(want_id)) {
                // A reply to an older request (should not happen with one
                // in-flight command, but do not lose it silently).
                continue;
            }
        }

        if (parsed.value.contains("error")) {
            const auto& err = parsed.value.at("error");
            reply.error_class = err.at("class").as_string();
            reply.error_desc = err.at("desc").as_string();
            return reply;
        }

        // QMP success replies carry "return" (not JSON-RPC's "result").
        reply.value = parsed.value.contains("return") ? parsed.value.at("return")
                                                     : json::Value();
        reply.ok = true;
        return reply;
    }
}

QmpReply QmpClient::execute(const std::string& command, const json::Value& arguments) {
    QmpReply failed;
    std::string error;

    if (!negotiated_ && command != "qmp_capabilities") {
        failed.error_class = "ProtocolError";
        failed.error_desc = "execute() before qmp_capabilities";
        return failed;
    }

    const long long id = next_id_++;
    json::Value request = json::Value::object();
    request["execute"] = json::Value(command);
    if (!arguments.is_null()) request["arguments"] = arguments;
    // QMP ids are unsigned integers; keep them small and sequential.
    request["id"] = json::Value(static_cast<int>(id));

    if (!transport_.send_line(json::dump(request, false), &error)) {
        failed.error_class = "TransportError";
        failed.error_desc = error.empty() ? "send failed" : error;
        return failed;
    }

    QmpReply reply = read_reply(id, &error);
    if (!reply.ok && reply.error_class.empty()) {
        reply.error_class = "TransportError";
        reply.error_desc = error.empty() ? "no reply" : error;
    }
    return reply;
}

QmpReply QmpClient::query_status() { return execute("query-status"); }

QmpReply QmpClient::quit() { return execute("quit"); }

QmpReply QmpClient::stop() { return execute("stop"); }

QmpReply QmpClient::cont() { return execute("cont"); }

QmpReply QmpClient::query_cpus() { return execute("query-cpus-fast"); }

QmpReply QmpClient::human_monitor(const std::string& command) {
    json::Value args = json::Value::object();
    args["command-line"] = json::Value(command);
    return execute("human-monitor-command", args);
}

std::vector<json::Value> QmpClient::take_events() {
    std::vector<json::Value> out;
    out.swap(events_);
    return out;
}

}  // namespace eum
