// vtb/errors.hpp - Exceptions thrown when talking to the device.
#pragma once

#include <cstdint>
#include <format>
#include <stdexcept>
#include <string>

namespace vtb {

/// Base for every device error.
class DeviceError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// The TCP connection is closed or never opened, e.g. QEMU isn't running or exited.
class LinkClosedError : public DeviceError {
public:
    using DeviceError::DeviceError;
};

/// No matching response arrived, even after all retries.
class TimeoutError : public DeviceError {
public:
    using DeviceError::DeviceError;
};

/// The device sent something that breaks the protocol (e.g. wrong payload size).
class ProtocolError : public DeviceError {
public:
    using DeviceError::DeviceError;
};

/// The device rejected a request with a NACK.
class NackError : public DeviceError {
public:
    NackError(std::uint8_t request_type, std::uint8_t code)
        : DeviceError(std::format("device rejected request 0x{:02X} with NACK code {}", request_type, code)),
          request_type_(request_type),
          code_(code)
    {
    }

    [[nodiscard]] std::uint8_t request_type() const noexcept { return request_type_; }
    [[nodiscard]] std::uint8_t code() const noexcept { return code_; }

private:
    std::uint8_t request_type_;
    std::uint8_t code_;
};

}  // namespace vtb
