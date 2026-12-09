// EUM Emulator - host side of the eum-input chardev (qemu-patch/0001).
//
// The QEMU chardev creates the pipe and waits for a client; this class is that
// client. One 24 byte eum::InputPacket per WriteFile call, no framing, no flush
// semantics to worry about: a partial write is a protocol error and we drop the
// packet rather than splitting it (a split packet would desynchronise the
// stream forever, a dropped sample costs one frame of input).
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>

#include "eum/ring.hpp"

namespace eum {
namespace win {

class InputPipe {
public:
    InputPipe() = default;
    ~InputPipe();
    InputPipe(const InputPipe&) = delete;
    InputPipe& operator=(const InputPipe&) = delete;

    // QEMU creates the pipe asynchronously, so a client that starts immediately
    // after CreateProcess usually finds ERROR_FILE_NOT_FOUND for a few
    // milliseconds. Retry until the deadline instead of giving up.
    bool connect(const std::string& path, int timeout_ms = 5000);
    bool write(const InputPacket& packet);
    void close();
    bool connected() const { return handle_ != nullptr; }

private:
    void* handle_ = nullptr;  // HANDLE; void* keeps this header Windows-free
};

// True when the host can speak to an eum-input chardev (i.e. we are on the
// platform the patch was built for).
bool input_pipe_supported();

}  // namespace win
}  // namespace eum
