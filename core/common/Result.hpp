#pragma once

#include <variant>
#include <string>
#include <utility>
#include <stdexcept>

namespace kms::core {

template <typename T, typename E = std::string>
class Result {
public:
    Result(const T& value) : m_data(std::in_place_index<0>, value) {}
    Result(T&& value) : m_data(std::in_place_index<0>, std::move(value)) {}

    [[nodiscard]] static Result ok(T value) {
        Result r;
        r.m_data.template emplace<0>(std::move(value));
        return r;
    }

    [[nodiscard]] static Result err(E error) {
        Result r;
        r.m_data.template emplace<1>(std::move(error));
        return r;
    }

    [[nodiscard]] static Result error(E error) {
        return err(std::move(error));
    }

    [[nodiscard]] bool isOk() const noexcept {
        return m_data.index() == 0;
    }

    [[nodiscard]] bool isError() const noexcept {
        return m_data.index() == 1;
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return isOk();
    }

    [[nodiscard]] const T& value() const {
        if (!isOk()) {
            throw std::runtime_error("Attempted to access value on Error Result");
        }
        return std::get<0>(m_data);
    }

    [[nodiscard]] T& value() {
        if (!isOk()) {
            throw std::runtime_error("Attempted to access value on Error Result");
        }
        return std::get<0>(m_data);
    }

    [[nodiscard]] const E& error() const {
        if (!isError()) {
            throw std::runtime_error("Attempted to access error on Ok Result");
        }
        return std::get<1>(m_data);
    }

    [[nodiscard]] T valueOr(T defaultValue) const {
        if (isOk()) {
            return std::get<0>(m_data);
        }
        return defaultValue;
    }

private:
    Result() : m_data(std::in_place_index<0>, T{}) {}
    std::variant<T, E> m_data;
};

// Specialization for void return type
template <typename E>
class Result<void, E> {
public:
    [[nodiscard]] static Result ok() {
        Result r;
        r.m_hasError = false;
        return r;
    }

    [[nodiscard]] static Result err(E error) {
        Result r;
        r.m_hasError = true;
        r.m_error = std::move(error);
        return r;
    }

    [[nodiscard]] static Result error(E error) {
        return err(std::move(error));
    }

    [[nodiscard]] bool isOk() const noexcept { return !m_hasError; }
    [[nodiscard]] bool isError() const noexcept { return m_hasError; }
    [[nodiscard]] explicit operator bool() const noexcept { return isOk(); }

    [[nodiscard]] const E& error() const {
        if (!m_hasError) {
            throw std::runtime_error("Attempted to access error on Ok Result");
        }
        return m_error;
    }

private:
    Result() : m_hasError(false) {}
    bool m_hasError{false};
    E m_error{};
};

} // namespace kms::core
