// EUM Emulator - Quick Boot backend implemented on top of the QMP client.
// SPDX-License-Identifier: Apache-2.0
#include "eum/qmp.hpp"
#include "eum/quickboot.hpp"

namespace eum {
namespace quickboot {
namespace {

class QmpBackend : public Backend {
public:
    explicit QmpBackend(QmpClient& client) : client_(client) {}

    bool pause(std::string* error) override {
        const QmpReply reply = client_.stop();
        if (!reply.ok) {
            if (error) *error = reply.error();
            return false;
        }
        return true;
    }

    bool resume(std::string* error) override {
        const QmpReply reply = client_.cont();
        if (!reply.ok) {
            if (error) *error = reply.error();
            return false;
        }
        return true;
    }

    bool is_running(bool* running, std::string* error) override {
        const QmpReply reply = client_.query_status();
        if (!reply.ok) {
            if (error) *error = reply.error();
            return false;
        }
        if (running) {
            *running = reply.value.at("running").as_bool(false) ||
                       reply.value.at("status").as_string() == "running";
        }
        return true;
    }

    bool hmp(const std::string& command, std::string* output, std::string* error) override {
        const QmpReply reply = client_.human_monitor(command);
        if (!reply.ok) {
            if (error) *error = reply.error();
            return false;
        }
        if (output) {
            *output = reply.value.is_string() ? reply.value.as_string() : std::string();
        }
        return true;
    }

private:
    QmpClient& client_;
};

}  // namespace

std::unique_ptr<Backend> make_qmp_backend(QmpClient& client) {
    return std::unique_ptr<Backend>(new QmpBackend(client));
}

}  // namespace quickboot
}  // namespace eum
