#include "HttpRouter.hpp"
#include <sstream>

namespace kms::server::http {

void HttpRouter::get(const std::string& path, HttpHandler handler) {
    addRoute(HttpMethod::Get, path, std::move(handler));
}

void HttpRouter::post(const std::string& path, HttpHandler handler) {
    addRoute(HttpMethod::Post, path, std::move(handler));
}

void HttpRouter::put(const std::string& path, HttpHandler handler) {
    addRoute(HttpMethod::Put, path, std::move(handler));
}

void HttpRouter::del(const std::string& path, HttpHandler handler) {
    addRoute(HttpMethod::Delete, path, std::move(handler));
}

void HttpRouter::addRoute(HttpMethod method, const std::string& path, HttpHandler handler) {
    m_routes.push_back(RouteEntry{method, path, std::move(handler)});
}

void HttpRouter::addMiddleware(HttpMiddleware middleware) {
    m_middlewares.push_back(std::move(middleware));
}

HttpResponse HttpRouter::route(const HttpRequest& request) const {
    if (request.method == HttpMethod::Options) {
        HttpResponse resp;
        resp.statusCode = 204;
        resp.statusText = "No Content";
        return resp;
    }

    // Execute middleware chain
    for (const auto& mw : m_middlewares) {
        auto maybeEarlyResp = mw(request);
        if (maybeEarlyResp.has_value()) {
            return maybeEarlyResp.value();
        }
    }

    for (const auto& entry : m_routes) {
        if (entry.method != request.method) continue;

        std::map<std::string, std::string> params;
        if (matchPath(entry.path, request.path, params)) {
            HttpRequest enrichedReq = request;
            for (const auto& [k, v] : params) {
                enrichedReq.queryParams[k] = v;
            }
            return entry.handler(enrichedReq);
        }
    }

    return HttpResponse::error(404, "Endpoint not found: " + request.path);
}

bool HttpRouter::matchPath(const std::string& routePath, const std::string& reqPath, std::map<std::string, std::string>& params) {
    if (routePath == reqPath) return true;

    auto splitSegments = [](const std::string& path) {
        std::vector<std::string> segs;
        std::stringstream ss(path);
        std::string s;
        while (std::getline(ss, s, '/')) {
            if (!s.empty()) segs.push_back(s);
        }
        return segs;
    };

    auto routeSegs = splitSegments(routePath);
    auto reqSegs = splitSegments(reqPath);

    if (routeSegs.size() != reqSegs.size()) return false;

    for (size_t i = 0; i < routeSegs.size(); ++i) {
        if (!routeSegs[i].empty() && routeSegs[i].front() == ':') {
            params[routeSegs[i].substr(1)] = reqSegs[i];
        } else if (routeSegs[i] != reqSegs[i]) {
            return false;
        }
    }

    return true;
}

} // namespace kms::server::http
