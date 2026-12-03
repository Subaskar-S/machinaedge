#pragma once

#include "machinaedge/result.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace machinaedge {

/// The only Modbus operations the gateway can perform. There is deliberately no write function:
/// the gateway never changes machine state (requirement 2.6, enforced by test_source_guards).
enum class ReadFunction : std::uint8_t { kHoldingRegisters = 3, kInputRegisters = 4 };

/// Protocol limit for one read request (Modbus application protocol specification).
inline constexpr std::uint16_t kMaxRegistersPerRequest = 125;
inline constexpr std::uint32_t kAddressSpace = 65536;

enum class ErrorKind : std::uint8_t {
    kConnectFailed,   ///< Could not open the connection (refused, unreachable, timeout).
    kTimeout,         ///< No (complete) response within the configured timeout.
    kConnectionLost,  ///< The peer closed or reset the connection.
    kException,       ///< The machine answered with a Modbus exception response.
    kProtocol,        ///< Malformed or unexpected response (bad frame, wrong unit or transaction).
    kInvalidRequest,  ///< The request itself is invalid; nothing was sent.
    kInvalidData,     ///< Registers were read but cannot be decoded (for example float32 NaN).
    kIo               ///< Any other operating system error.
};

struct ModbusError {
    ErrorKind kind{ErrorKind::kIo};
    int exception_code{0};  ///< Modbus exception code for kException, else 0.
    std::string message;
};

[[nodiscard]] std::string_view to_string(ErrorKind kind) noexcept;

/// After these errors the TCP stream may be out of sync, so the connection must be dropped.
[[nodiscard]] bool requires_reconnect(ErrorKind kind) noexcept;

using RegisterReadResult = Result<std::vector<std::uint16_t>, ModbusError>;

/// One connection to one Modbus unit. Implementations are used by a single thread.
/// Every operation is bounded by the configured timeout.
class IModbusTransport {
  public:
    IModbusTransport() = default;
    IModbusTransport(const IModbusTransport&) = delete;
    IModbusTransport& operator=(const IModbusTransport&) = delete;
    IModbusTransport(IModbusTransport&&) = delete;
    IModbusTransport& operator=(IModbusTransport&&) = delete;
    virtual ~IModbusTransport() = default;

    /// Open the connection. Returns nullopt on success. Idempotent when already connected.
    [[nodiscard]] virtual std::optional<ModbusError> connect() = 0;
    virtual void disconnect() noexcept = 0;
    [[nodiscard]] virtual bool connected() const noexcept = 0;

    /// Read `count` registers starting at the zero-based PDU `address`.
    [[nodiscard]] virtual RegisterReadResult
    read_registers(ReadFunction function, std::uint16_t address, std::uint16_t count) = 0;
};

/// Validate a read request before any I/O. Returns nullopt when valid.
[[nodiscard]] std::optional<ModbusError> validate_read_request(std::uint16_t address,
                                                               std::uint16_t count);

}  // namespace machinaedge
