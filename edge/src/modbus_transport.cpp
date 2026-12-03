#include "machinaedge/modbus_transport.hpp"

namespace machinaedge {

std::string_view to_string(ErrorKind kind) noexcept {
    switch (kind) {
    case ErrorKind::kConnectFailed:
        return "connect_failed";
    case ErrorKind::kTimeout:
        return "timeout";
    case ErrorKind::kConnectionLost:
        return "connection_lost";
    case ErrorKind::kException:
        return "modbus_exception";
    case ErrorKind::kProtocol:
        return "protocol_error";
    case ErrorKind::kInvalidRequest:
        return "invalid_request";
    case ErrorKind::kInvalidData:
        return "invalid_data";
    case ErrorKind::kIo:
        break;
    }
    return "io_error";
}

bool requires_reconnect(ErrorKind kind) noexcept {
    switch (kind) {
    case ErrorKind::kException:
    case ErrorKind::kInvalidRequest:
    case ErrorKind::kInvalidData:
        return false;
    case ErrorKind::kConnectFailed:
    case ErrorKind::kTimeout:
    case ErrorKind::kConnectionLost:
    case ErrorKind::kProtocol:
    case ErrorKind::kIo:
        break;
    }
    return true;
}

std::optional<ModbusError> validate_read_request(std::uint16_t address, std::uint16_t count) {
    if (count == 0 || count > kMaxRegistersPerRequest) {
        return ModbusError{ErrorKind::kInvalidRequest, 0,
                           "register count must be between 1 and " +
                               std::to_string(kMaxRegistersPerRequest) + ", got " +
                               std::to_string(count)};
    }
    if (static_cast<std::uint32_t>(address) + count > kAddressSpace) {
        return ModbusError{ErrorKind::kInvalidRequest, 0,
                           "request would extend past register 65535"};
    }
    return std::nullopt;
}

}  // namespace machinaedge
