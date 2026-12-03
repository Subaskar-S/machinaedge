#pragma once

#include <type_traits>
#include <utility>
#include <variant>

namespace machinaedge {

/// Value-or-error for operations whose failure is expected (I/O, parsing). Not for programmer
/// errors. T and E must be different types (use a small error struct when both would be a string).
/// std::expected is not assumed to be available (see .kiro/steering/coding-standards.md).
template <typename T, typename E> class Result {
    static_assert(!std::is_same_v<T, E>, "Result<T, E> needs distinct value and error types");

  public:
    Result(T value)
        : data_(std::in_place_index<0>, std::move(value)) {}  // NOLINT: implicit by design
    Result(E error)
        : data_(std::in_place_index<1>, std::move(error)) {}  // NOLINT: implicit by design

    [[nodiscard]] bool ok() const noexcept {
        return data_.index() == 0;
    }

    /// Precondition: ok(). Throws std::bad_variant_access otherwise.
    [[nodiscard]] const T& value() const& {
        return std::get<0>(data_);
    }
    [[nodiscard]] T take_value() && {
        return std::get<0>(std::move(data_));
    }

    /// Precondition: !ok(). Throws std::bad_variant_access otherwise.
    [[nodiscard]] const E& error() const& {
        return std::get<1>(data_);
    }

  private:
    std::variant<T, E> data_;
};

}  // namespace machinaedge
