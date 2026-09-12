#pragma once

#include "HttpRequest.hpp"
#include "HttpResponse.hpp"
#include <functional>
#include <vector>
#include <string>
#include <optional>

namespace kms::server::http {

using HttpHandler = std::function<HttpResponse(const HttpRequest&)>;
using HttpMiddleware = std::function<std::optional<HttpResponse>(const HttpRequest&)>;

struct RouteEntry {
    HttpMethod method;
    std::string path;
    HttpHandler handler;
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
    std::vector<HttpMiddleware> m_middlewares;

    static bool matchPath(const std::string& routePath, const std::string& reqPath, std::map<std::string, std::string>& params);
};

} // namespace kms::server::http
