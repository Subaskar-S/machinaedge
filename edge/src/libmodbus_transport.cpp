#include "machinaedge/libmodbus_transport.hpp"

#include <modbus/modbus.h>

#include <cerrno>
#include <csignal>
#include <limits>
#include <string>
#include <utility>

namespace machinaedge {
namespace {

constexpr std::int64_t kMicrosPerMilli = 1000;
constexpr std::int64_t kMillisPerSecond = 1000;

std::string endpoint_text(const ConnectionSettings& settings) {
    return settings.host + ":" + std::to_string(settings.port) + " unit " +
           std::to_string(settings.unit_id);
}

bool is_connection_lost_errno(int error) noexcept {
    return error == ECONNRESET || error == EPIPE || error == ECONNABORTED || error == ENOTCONN ||
           error == EBADF;
}

bool is_modbus_exception_errno(int error) noexcept {
    return error > MODBUS_ENOBASE && error < MODBUS_ENOBASE + MODBUS_EXCEPTION_MAX;
}

/// Translate errno after a failed libmodbus read into a typed error.
ModbusError classify_read_error(int error, const ConnectionSettings& settings) {
    const std::string where = " (" + endpoint_text(settings) + ")";
    if (is_modbus_exception_errno(error)) {
        const int code = error - MODBUS_ENOBASE;
        return {ErrorKind::kException, code,
                std::string("machine returned Modbus exception ") + std::to_string(code) + ": " +
                    modbus_strerror(error) + where};
    }
    if (error == ETIMEDOUT) {
        return {ErrorKind::kTimeout, 0, "no response within timeout" + where};
    }
    if (is_connection_lost_errno(error)) {
        return {ErrorKind::kConnectionLost, 0,
                std::string("connection lost: ") + modbus_strerror(error) + where};
    }
    if (error >= MODBUS_ENOBASE) {
        return {ErrorKind::kProtocol, 0,
                std::string("protocol error: ") + modbus_strerror(error) + where};
    }
    return {ErrorKind::kIo, 0, std::string("I/O error: ") + modbus_strerror(error) + where};
}

void set_timeouts(modbus_t* context, std::chrono::milliseconds timeout) {
    const auto millis = static_cast<std::int64_t>(timeout.count());
    const auto seconds = static_cast<std::uint32_t>(millis / kMillisPerSecond);
    const auto micros = static_cast<std::uint32_t>((millis % kMillisPerSecond) * kMicrosPerMilli);
    // Both bounds use the same value so a stalled or trickling peer cannot block the poller longer.
    modbus_set_response_timeout(context, seconds, micros);
    modbus_set_byte_timeout(context, seconds, micros);
}

}  // namespace

struct LibmodbusTransport::Context {
    modbus_t* handle{nullptr};
    bool connected{false};

    Context() = default;
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;
    Context(Context&&) = delete;
    Context& operator=(Context&&) = delete;
    ~Context() {
        if (handle != nullptr) {
            modbus_close(handle);
            modbus_free(handle);
        }
    }
};

LibmodbusTransport::LibmodbusTransport(ConnectionSettings settings)
    : settings_(std::move(settings)), context_(std::make_unique<Context>()) {}

LibmodbusTransport::~LibmodbusTransport() = default;

std::optional<ModbusError> LibmodbusTransport::connect() {
    if (context_->connected) {
        return std::nullopt;
    }
    const std::string where = " (" + endpoint_text(settings_) + ")";
    if (context_->handle == nullptr) {
        context_->handle =
            modbus_new_tcp_pi(settings_.host.c_str(), std::to_string(settings_.port).c_str());
        if (context_->handle == nullptr) {
            return ModbusError{ErrorKind::kConnectFailed, 0,
                               std::string("cannot create Modbus context: ") +
                                   modbus_strerror(errno) + where};
        }
        set_timeouts(context_->handle, settings_.timeout);
        if (modbus_set_slave(context_->handle, settings_.unit_id) != 0) {
            const std::string reason = modbus_strerror(errno);
            modbus_free(context_->handle);
            context_->handle = nullptr;
            return ModbusError{ErrorKind::kInvalidRequest, 0, "invalid unit id: " + reason + where};
        }
    }
    if (modbus_connect(context_->handle) != 0) {
        const int error = errno;
        // The system resolver failure and a refused connection both surface as ECONNREFUSED here,
        // so the message names both possibilities.
        const std::string reason =
            error == ETIMEDOUT
                ? std::string("connection timed out")
                : std::string(modbus_strerror(error)) +
                      (error == ECONNREFUSED ? " (or host name could not be resolved)" : "");
        return ModbusError{ErrorKind::kConnectFailed, 0, reason + where};
    }
    context_->connected = true;
    return std::nullopt;
}

void LibmodbusTransport::disconnect() noexcept {
    if (context_->handle != nullptr && context_->connected) {
        modbus_close(context_->handle);
    }
    context_->connected = false;
}

bool LibmodbusTransport::connected() const noexcept {
    return context_->connected;
}

RegisterReadResult LibmodbusTransport::read_registers(ReadFunction function, std::uint16_t address,
                                                      std::uint16_t count) {
    if (auto invalid = validate_read_request(address, count)) {
        return *invalid;
    }
    if (!context_->connected) {
        return ModbusError{ErrorKind::kConnectionLost, 0,
                           "not connected (" + endpoint_text(settings_) + ")"};
    }
    std::vector<std::uint16_t> words(count);
    errno = 0;
    const int read =
        function == ReadFunction::kHoldingRegisters
            ? modbus_read_registers(context_->handle, address, count, words.data())
            : modbus_read_input_registers(context_->handle, address, count, words.data());
    if (read >= 0 && static_cast<std::uint16_t>(read) == count) {
        return words;
    }
    ModbusError error = read < 0 ? classify_read_error(errno, settings_)
                                 : ModbusError{ErrorKind::kProtocol, 0,
                                               "short read: expected " + std::to_string(count) +
                                                   " registers, got " + std::to_string(read)};
    if (requires_reconnect(error.kind)) {
        disconnect();
    }
    return error;
}

void ignore_sigpipe() noexcept {
    std::signal(SIGPIPE, SIG_IGN);
}

}  // namespace machinaedge
