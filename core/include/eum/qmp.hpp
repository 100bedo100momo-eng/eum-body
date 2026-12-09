// EUM Emulator - minimal QMP (QEMU Machine Protocol) client.
//
// QMP is how the UI talks to the VM after launch: query status, ask for a
// clean shutdown, trigger a Quick Boot savevm, read block stats. The protocol
// is line delimited JSON-RPC 2.0 with a greeting and an explicit capabilities
// handshake, plus asynchronous events interleaved with replies -- the client
// below handles all of that and keeps events for whoever wants them.
//
// The transport is an interface so the protocol logic is testable without a
// socket (see tests/test_main.cpp) and so the Windows build can use Winsock
// while CI uses POSIX sockets.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <vector>

#include "eum/json.hpp"

namespace eum {

class QmpTransport {
public:
    virtual ~QmpTransport() = default;
    virtual bool open(std::string* error) = 0;
    virtual void close() = 0;
    // Sends one line; the implementation appends CRLF.
    virtual bool send_line(const std::string& line, std::string* error) = 0;
    // Reads one CRLF/LF terminated line. timeout_ms < 0 blocks.
    virtual bool read_line(std::string* line, int timeout_ms, std::string* error) = 0;
};

struct QmpReply {
    bool ok = false;
    json::Value value;  // the "return" payload; stays Null on error
    std::string error_class;
    std::string error_desc;
    std::string raw;  // the reply line, for the diagnostics log

    std::string error() const { return error_class.empty() ? std::string() : error_class + ": " + error_desc; }
};

class QmpClient {
public:
    explicit QmpClient(QmpTransport& transport) : transport_(transport) {}

    // Sends qmp_capabilities after checking the greeting. Must be called once.
    bool handshake(std::string* error);

    // Executes a command. `arguments` may be Null for commands without args.
    QmpReply execute(const std::string& command, const json::Value& arguments = json::Value());

    // Convenience wrappers used by the UI.
    QmpReply query_status();
    QmpReply quit();
    QmpReply stop();
    QmpReply cont();
    QmpReply query_cpus();
    QmpReply human_monitor(const std::string& command);

    // Events seen while waiting for replies (0..n). Cleared by take_events().
    const std::vector<json::Value>& events() const { return events_; }
    std::vector<json::Value> take_events();

    bool negotiated() const { return negotiated_; }

    // Reply timeout. savevm on a multi-GB guest writes the whole RAM image
    // before QMP answers, so Quick Boot raises this above the 10 s default.
    void set_timeout_ms(int ms) { timeout_ms_ = ms > 0 ? ms : 10000; }
    int timeout_ms() const { return timeout_ms_; }

private:
    QmpReply read_reply(long long want_id, std::string* error);

    QmpTransport& transport_;
    bool negotiated_ = false;
    long long next_id_ = 1;
    std::vector<json::Value> events_;
    int timeout_ms_ = 10000;
};

// Opens a TCP connection to a QMP server (QEMU started with
// -qmp tcp:127.0.0.1:<port>,server,nowait). Returns nullptr on platforms
// without a transport implementation.
class TcpQmpTransport : public QmpTransport {
public:
    TcpQmpTransport(std::string host, int port);
    ~TcpQmpTransport() override;

    bool open(std::string* error) override;
    void close() override;
    bool send_line(const std::string& line, std::string* error) override;
    bool read_line(std::string* line, int timeout_ms, std::string* error) override;

private:
    std::string host_;
    int port_;
    long long fd_ = -1;  // SOCKET on Windows, int elsewhere
    std::string buffer_;
};

}  // namespace eum
