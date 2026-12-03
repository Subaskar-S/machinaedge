#pragma once

// A tiny scripted Modbus TCP server for transport tests. It speaks just enough of the protocol to
// reproduce failures a real machine produces: exception responses, truncated frames, silence and
// dropped connections. Each incoming request consumes the next scripted behaviour.

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace machinaedge::testing {

struct ScriptedReply {
    enum class Kind {
        kRegisters,        ///< Normal response carrying `registers`.
        kException,        ///< Exception response with `exception_code`.
        kTruncated,        ///< Send part of a valid response, then close the connection.
        kSilent,           ///< Read the request and never answer.
        kClose,            ///< Close the connection without answering.
        kGarbage,          ///< Send bytes that are not a Modbus frame.
        kWrongTransaction  ///< Valid response but with a different transaction id.
    };
    Kind kind{Kind::kRegisters};
    std::vector<std::uint16_t> registers;
    std::uint8_t exception_code{2};
};

struct ReceivedRequest {
    std::uint8_t unit{0};
    std::uint8_t function{0};
    std::uint16_t address{0};
    std::uint16_t count{0};
};

class FakeModbusServer {
  public:
    FakeModbusServer() {
        listener_ = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        int enable = 1;
        ::setsockopt(listener_, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof enable);
        ::bind(listener_, reinterpret_cast<sockaddr*>(&address), sizeof address);  // NOLINT
        ::listen(listener_, 8);
        socklen_t length = sizeof address;
        ::getsockname(listener_, reinterpret_cast<sockaddr*>(&address), &length);  // NOLINT
        port_ = ntohs(address.sin_port);
        thread_ = std::thread([this] { serve(); });
    }
    FakeModbusServer(const FakeModbusServer&) = delete;
    FakeModbusServer& operator=(const FakeModbusServer&) = delete;
    FakeModbusServer(FakeModbusServer&&) = delete;
    FakeModbusServer& operator=(FakeModbusServer&&) = delete;
    ~FakeModbusServer() {
        stop_.store(true);
        ::shutdown(listener_, SHUT_RDWR);
        ::close(listener_);
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    [[nodiscard]] std::uint16_t port() const {
        return port_;
    }
    [[nodiscard]] int connections() const {
        return connections_.load();
    }

    void script(ScriptedReply reply) {
        const std::scoped_lock lock(mutex_);
        replies_.push_back(std::move(reply));
    }

    [[nodiscard]] std::vector<ReceivedRequest> requests() const {
        const std::scoped_lock lock(mutex_);
        return requests_;
    }

  private:
    static constexpr std::size_t kRequestSize =
        12;  // MBAP header (7) + function (1) + address, count (4)

    static bool read_exact(int socket, std::uint8_t* buffer, std::size_t size) {
        std::size_t done = 0;
        while (done < size) {
            const ssize_t got = ::recv(socket, buffer + done, size - done, 0);  // NOLINT
            if (got <= 0) {
                return false;
            }
            done += static_cast<std::size_t>(got);
        }
        return true;
    }

    static void send_all(int socket, const std::vector<std::uint8_t>& bytes) {
        std::size_t done = 0;
        while (done < bytes.size()) {
            const ssize_t sent =
                ::send(socket, bytes.data() + done, bytes.size() - done, 0);  // NOLINT
            if (sent <= 0) {
                return;
            }
            done += static_cast<std::size_t>(sent);
        }
    }

    static void put16(std::vector<std::uint8_t>& out, std::uint16_t value) {
        out.push_back(static_cast<std::uint8_t>(value >> 8U));
        out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    }

    static std::vector<std::uint8_t>
    register_frame(const std::array<std::uint8_t, kRequestSize>& request,
                   const ScriptedReply& reply, std::uint16_t transaction) {
        std::vector<std::uint8_t> frame;
        put16(frame, transaction);
        put16(frame, 0);
        put16(frame, static_cast<std::uint16_t>(3 + (reply.registers.size() * 2)));
        frame.push_back(request[6]);
        frame.push_back(request[7]);
        frame.push_back(static_cast<std::uint8_t>(reply.registers.size() * 2));
        for (const std::uint16_t word : reply.registers) {
            put16(frame, word);
        }
        return frame;
    }

    void serve() {
        while (!stop_.load()) {
            const int client = ::accept(listener_, nullptr, nullptr);
            if (client < 0) {
                return;
            }
            ++connections_;
            timeval tick{0, 100000};
            ::setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &tick, sizeof tick);
            handle(client);
            ::close(client);
        }
    }

    void handle(int client) {
        std::array<std::uint8_t, kRequestSize> request{};
        while (!stop_.load()) {
            if (!read_exact(client, request.data(), request.size())) {
                return;
            }
            ScriptedReply reply;
            {
                const std::scoped_lock lock(mutex_);
                requests_.push_back(
                    {request[6], request[7],
                     static_cast<std::uint16_t>((request[8] << 8U) | request[9]),
                     static_cast<std::uint16_t>((request[10] << 8U) | request[11])});
                if (!replies_.empty()) {
                    reply = replies_.front();
                    replies_.pop_front();
                }
            }
            const auto transaction = static_cast<std::uint16_t>((request[0] << 8U) | request[1]);
            switch (reply.kind) {
            case ScriptedReply::Kind::kRegisters:
                send_all(client, register_frame(request, reply, transaction));
                break;
            case ScriptedReply::Kind::kWrongTransaction:
                send_all(client, register_frame(request, reply,
                                                static_cast<std::uint16_t>(transaction + 7)));
                break;
            case ScriptedReply::Kind::kException: {
                std::vector<std::uint8_t> frame;
                put16(frame, transaction);
                put16(frame, 0);
                put16(frame, 3);
                frame.push_back(request[6]);
                frame.push_back(static_cast<std::uint8_t>(request[7] | 0x80U));
                frame.push_back(reply.exception_code);
                send_all(client, frame);
                break;
            }
            case ScriptedReply::Kind::kTruncated: {
                std::vector<std::uint8_t> frame = register_frame(request, reply, transaction);
                frame.resize(std::min<std::size_t>(frame.size() - 1, 9));
                send_all(client, frame);
                return;
            }
            case ScriptedReply::Kind::kGarbage:
                send_all(client, std::vector<std::uint8_t>{0xDE, 0xAD, 0xBE, 0xEF, 0xDE, 0xAD, 0xBE,
                                                           0xEF, 0x01, 0x02});
                break;
            case ScriptedReply::Kind::kSilent:
                while (!stop_.load()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
                return;
            case ScriptedReply::Kind::kClose:
                return;
            }
        }
    }

    int listener_{-1};
    std::uint16_t port_{0};
    std::atomic<bool> stop_{false};
    std::atomic<int> connections_{0};
    mutable std::mutex mutex_;
    std::deque<ScriptedReply> replies_;
    std::vector<ReceivedRequest> requests_;
    std::thread thread_;
};

}  // namespace machinaedge::testing
