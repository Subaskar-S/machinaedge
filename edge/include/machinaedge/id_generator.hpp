#pragma once

#include <mutex>
#include <random>
#include <string>

namespace machinaedge {

/// Source of unique ids for messages and events, injected so tests are deterministic.
class IIdGenerator {
  public:
    IIdGenerator() = default;
    IIdGenerator(const IIdGenerator&) = delete;
    IIdGenerator& operator=(const IIdGenerator&) = delete;
    IIdGenerator(IIdGenerator&&) = delete;
    IIdGenerator& operator=(IIdGenerator&&) = delete;
    virtual ~IIdGenerator() = default;

    /// A new lowercase RFC 4122 version 4 UUID. Thread-safe.
    [[nodiscard]] virtual std::string new_uuid() = 0;
};

/// Random UUIDs seeded from the operating system. Consumers de-duplicate on these ids, so
/// collisions would silently drop data; 122 random bits make that negligible.
class RandomUuidGenerator final : public IIdGenerator {
  public:
    RandomUuidGenerator();
    [[nodiscard]] std::string new_uuid() override;

  private:
    std::mutex mutex_;
    std::mt19937_64 engine_;
};

}  // namespace machinaedge
