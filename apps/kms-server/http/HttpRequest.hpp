#pragma once

#include <string>
#include <string_view>
#include <map>
#include <sstream>
#include "core/common/Types.hpp"
#include "core/serialization/JsonSerializer.hpp"

namespace kms::server::http {

enum class HttpMethod {
    Get,
    Post,
    Put,
    Delete,
    Options,
    Unknown
};

[[nodiscard]] constexpr std::string_view httpMethodToString(HttpMethod m) noexcept {
    switch (m) {
        case HttpMethod::Get: return "GET";
        case HttpMethod::Post: return "POST";
        case HttpMethod::Put: return "PUT";
        case HttpMethod::Delete: return "DELETE";
        case HttpMethod::Options: return "OPTIONS";
        default: return "UNKNOWN";
    }
}

[[nodiscard]] inline HttpMethod stringToHttpMethod(std::string_view s) noexcept {
    if (s == "GET") return HttpMethod::Get;
    if (s == "POST") return HttpMethod::Post;
    if (s == "PUT") return HttpMethod::Put;
    if (s == "DELETE") return HttpMethod::Delete;
    if (s == "OPTIONS") return HttpMethod::Options;
    return HttpMethod::Unknown;
}

struct HttpRequest {
    HttpMethod method{HttpMethod::Unknown};
    std::string path{"/"};
    std::string queryString{};
    std::map<std::string, std::string> queryParams{};
    std::map<std::string, std::string> pathParams{};
    std::map<std::string, std::string> headers{};
    std::string body{};
    std::string clientIp{"127.0.0.1"};

    [[nodiscard]] std::string getHeader(const std::string& name, const std::string& def = "") const {
        for (const auto& [k, v] : headers) {
            if (core::iequals(k, name)) {
                return v;
            }
        }
        return def;
    }

    [[nodiscard]] std::string getPathParam(const std::string& name, const std::string& def = "") const {
        auto it = pathParams.find(name);
        return (it != pathParams.end()) ? it->second : def;
    }

    [[nodiscard]] std::string getQueryParam(const std::string& name, const std::string& def = "") const {
        auto it = queryParams.find(name);
        return (it != queryParams.end()) ? it->second : def;
    }

    [[nodiscard]] std::string getBearerToken() const {
        std::string auth = getHeader("Authorization");
        size_t start = auth.find_first_not_of(" \t");
        if (start != std::string::npos) {
            auth = auth.substr(start);
        }
        if (auth.size() >= 7) {
            std::string prefix = auth.substr(0, 7);
            if (core::iequals(prefix, "Bearer ")) {
                std::string token = auth.substr(7);
                size_t first = token.find_first_not_of(" \t");
                if (first == std::string::npos) return "";
                size_t last = token.find_last_not_of(" \t\r\n");
                return token.substr(first, (last - first + 1));
            }
        }
        return "";
    }

    [[nodiscard]] core::json::Value json() const {
        return core::json::Value::parse(body);
    }
};

} // namespace kms::server::http
