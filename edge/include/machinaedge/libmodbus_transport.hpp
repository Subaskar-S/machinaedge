#pragma once

#include "machinaedge/machine_config.hpp"
#include "machinaedge/modbus_transport.hpp"

#include <memory>

namespace machinaedge {

/// Modbus TCP transport backed by libmodbus. Owns the libmodbus context (RAII).
/// Host names are resolved with getaddrinfo, so Docker Compose service names work.
/// Callers must ignore SIGPIPE (see ignore_sigpipe) because a peer that closes the connection can
/// otherwise terminate the process on write.
class LibmodbusTransport final : public IModbusTransport {
  public:
    explicit LibmodbusTransport(ConnectionSettings settings);
    ~LibmodbusTransport() override;
    LibmodbusTransport(const LibmodbusTransport&) = delete;
    LibmodbusTransport& operator=(const LibmodbusTransport&) = delete;
    LibmodbusTransport(LibmodbusTransport&&) = delete;
    LibmodbusTransport& operator=(LibmodbusTransport&&) = delete;

    [[nodiscard]] std::optional<ModbusError> connect() override;
    void disconnect() noexcept override;
    [[nodiscard]] bool connected() const noexcept override;
    [[nodiscard]] RegisterReadResult read_registers(ReadFunction function, std::uint16_t address,
                                                    std::uint16_t count) override;

  private:
    struct Context;
    ConnectionSettings settings_;
    std::unique_ptr<Context> context_;
};

/// Make a write to a closed socket return an error instead of killing the process.
void ignore_sigpipe() noexcept;

}  // namespace machinaedge
