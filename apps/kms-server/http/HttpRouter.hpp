#pragma once

#include "HttpRequest.hpp"
#include "HttpResponse.hpp"
#include <functional>
#include <vector>
#include <string>
#include <optional>

#include <string_view>
#include <map>
#include <unordered_map>

namespace kms::server::http {

using HttpHandler = std::function<HttpResponse(const HttpRequest&)>;
using HttpMiddleware = std::function<std::optional<HttpResponse>(const HttpRequest&)>;

struct RouteSegment {
    std::string value;
    bool isParam{false};
    std::string paramName;
};

struct RouteEntry {
    HttpMethod method;
    std::string path;
    HttpHandler handler;
    bool isParameterized{false};
    std::vector<RouteSegment> segments;
    size_t segmentCount{0};
};

class HttpRouter {
public:
    HttpRouter() = default;

    void get(const std::string& path, HttpHandler handler);
    void post(const std::string& path, HttpHandler handler);
    void put(const std::string& path, HttpHandler handler);
    void del(const std::string& path, HttpHandler handler);
    void addRoute(HttpMethod method, const std::string& path, HttpHandler handler);
    void addMiddleware(HttpMiddleware middleware);

    [[nodiscard]] HttpResponse route(const HttpRequest& request) const;

private:
    std::vector<RouteEntry> m_routes;
    // Fast O(1) exact-match lookup: method -> (path -> handler)
    std::map<HttpMethod, std::unordered_map<std::string, HttpHandler>> m_exactRoutes;
    // Parameterized routes (e.g. /api/v1/devices/:id/approve)
    std::vector<RouteEntry> m_parameterizedRoutes;
    std::vector<HttpMiddleware> m_middlewares;

    static std::vector<std::string_view> splitPathSegments(std::string_view path);
    static bool matchParameterized(const RouteEntry& entry, const std::vector<std::string_view>& reqSegs, std::map<std::string, std::string>& params);
};

} // namespace kms::server::http
