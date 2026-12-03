#include "machinaedge/mosquitto_sink.hpp"

#include <mosquitto.h>

#include <climits>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <set>
#include <utility>
namespace machinaedge {
namespace {
constexpr int kQosAtLeastOnce = 1;
constexpr std::size_t kMaxTrackedMessageIds = 4096;
/// Library init/cleanup are process wide and reference counted by hand.
class LibraryGuard {
  public:
    LibraryGuard() {
        const std::scoped_lock lock(mutex());
        if (count()++ == 0) {
            mosquitto_lib_init();
        }
    }
    LibraryGuard(const LibraryGuard&) = delete;
    LibraryGuard& operator=(const LibraryGuard&) = delete;
    LibraryGuard(LibraryGuard&&) = delete;
    LibraryGuard& operator=(LibraryGuard&&) = delete;
    ~LibraryGuard() {
        const std::scoped_lock lock(mutex());
        if (--count() == 0) {
            mosquitto_lib_cleanup();
        }
    }

  private:
    static std::mutex& mutex() {
        static std::mutex instance;
        return instance;
    }
    static int& count() {
        static int instance = 0;
        return instance;
    }
};
struct MosquittoDeleter {
    void operator()(mosquitto* client) const noexcept {
        if (client != nullptr) {
            mosquitto_destroy(client);
        }
    }
};
}  // namespace
struct MosquittoSink::Impl {
    explicit Impl(const IClock& clock_in) : clock(&clock_in) {}
    const IClock* clock;
    LibraryGuard library;
    std::unique_ptr<mosquitto, MosquittoDeleter> client;
    bool loop_started{false};
    mutable std::mutex mutex;
    std::condition_variable acknowledged_changed;
    SinkState state{SinkState::kReconnecting};
    std::optional<std::chrono::system_clock::time_point> last_connected;
    std::set<int> acknowledged;  ///< Message ids with a PUBACK nobody collected yet.
    std::set<int> abandoned;     ///< Ids whose caller gave up; a late PUBACK must not be reused.
    void on_connect(int reason) {
        const std::scoped_lock lock(mutex);
        if (reason == 0) {
            state = SinkState::kConnected;
            last_connected = clock->now();
        } else {
            state = SinkState::kReconnecting;
        }
        acknowledged_changed.notify_all();
    }
    void on_disconnect() {
        const std::scoped_lock lock(mutex);
        state = SinkState::kReconnecting;
        acknowledged.clear();
        acknowledged_changed.notify_all();
    }
    void on_publish(int message_id) {
        const std::scoped_lock lock(mutex);
        if (abandoned.erase(message_id) == 0) {
            acknowledged.insert(message_id);
        }
        acknowledged_changed.notify_all();
    }
};
namespace {
MosquittoSink::Impl& impl_of(void* user_data) {
    return *static_cast<MosquittoSink::Impl*>(user_data);
}
void connect_callback(mosquitto* /*client*/, void* user_data, int reason) {
    impl_of(user_data).on_connect(reason);
}
void disconnect_callback(mosquitto* /*client*/, void* user_data, int /*reason*/) {
    impl_of(user_data).on_disconnect();
}
void publish_callback(mosquitto* /*client*/, void* user_data, int message_id) {
    impl_of(user_data).on_publish(message_id);
}
}  // namespace
MosquittoSink::MosquittoSink(PassKey /*key*/, std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}
MosquittoSink::~MosquittoSink() {
    if (impl_->client) {
        (void)mosquitto_disconnect(impl_->client.get());
        if (impl_->loop_started) {
            (void)mosquitto_loop_stop(impl_->client.get(), false);
        }
    }
}
std::unique_ptr<MosquittoSink> MosquittoSink::start(const MqttOptions& options, const IClock& clock,
                                                    std::string& error) {
    auto impl = std::make_unique<Impl>(clock);
    // Clean session: durability is the outbox's job, not the broker's.
    impl->client.reset(mosquitto_new(
        options.client_id.empty() ? nullptr : options.client_id.c_str(), true, impl.get()));
    mosquitto* client = impl->client.get();
    if (client == nullptr) {
        error = "cannot create the MQTT client";
        return nullptr;
    }
    if (options.username) {
        const char* password = options.password ? options.password->c_str() : nullptr;
        if (mosquitto_username_pw_set(client, options.username->c_str(), password) !=
            MOSQ_ERR_SUCCESS) {
            error = "cannot set the MQTT credentials";
            return nullptr;
        }
    }
    (void)mosquitto_reconnect_delay_set(client, kMinReconnectDelaySeconds,
                                        kMaxReconnectDelaySeconds, true);
    mosquitto_connect_callback_set(client, connect_callback);
    mosquitto_disconnect_callback_set(client, disconnect_callback);
    mosquitto_publish_callback_set(client, publish_callback);
    if (const int code = mosquitto_connect_async(client, options.host.c_str(), options.port,
                                                 options.keepalive_seconds);
        code != MOSQ_ERR_SUCCESS) {
        error = std::string("cannot start connecting: ") + mosquitto_strerror(code);
        return nullptr;
    }
    if (const int code = mosquitto_loop_start(client); code != MOSQ_ERR_SUCCESS) {
        error = std::string("cannot start the MQTT network thread: ") + mosquitto_strerror(code);
        return nullptr;
    }
    impl->loop_started = true;
    return std::make_unique<MosquittoSink>(PassKey{}, std::move(impl));
}
std::optional<SinkError> MosquittoSink::publish(const std::string& topic,
                                                const std::string& payload, bool retain,
                                                std::chrono::milliseconds timeout) {
    Impl& impl = *impl_;
    {
        const std::scoped_lock lock(impl.mutex);
        if (impl.state != SinkState::kConnected) {
            return SinkError{"broker not connected"};
        }
    }
    if (payload.size() > static_cast<std::size_t>(INT_MAX)) {
        return SinkError{"payload too large"};
    }
    int message_id = 0;
    if (const int code = mosquitto_publish(impl.client.get(), &message_id, topic.c_str(),
                                           static_cast<int>(payload.size()), payload.data(),
                                           kQosAtLeastOnce, retain);
        code != MOSQ_ERR_SUCCESS) {
        return SinkError{std::string("publish failed: ") + mosquitto_strerror(code)};
    }
    std::unique_lock lock(impl.mutex);
    const bool done = impl.acknowledged_changed.wait_for(lock, timeout, [&impl, message_id] {
        return impl.acknowledged.contains(message_id) || impl.state != SinkState::kConnected;
    });
    if (done && impl.acknowledged.erase(message_id) > 0) {
        return std::nullopt;
    }
    if (impl.abandoned.size() >= kMaxTrackedMessageIds) {
        impl.abandoned.clear();
    }
    impl.abandoned.insert(message_id);
    return SinkError{done ? "connection lost before the broker acknowledged"
                          : "no acknowledgement from the broker in time"};
}
SinkStatus MosquittoSink::status() const {
    const std::scoped_lock lock(impl_->mutex);
    return SinkStatus{impl_->state, impl_->last_connected};
}
}  // namespace machinaedge
