#include "HttpRouter.hpp"
#include <cstdio>
#include <sstream>
#include <stdexcept>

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

std::vector<std::string_view> HttpRouter::splitPathSegments(std::string_view path) {
    std::vector<std::string_view> segs;
    size_t start = 0;
    while (start < path.size()) {
        while (start < path.size() && path[start] == '/') ++start;
        if (start >= path.size()) break;
        size_t end = path.find('/', start);
        if (end == std::string_view::npos) {
            segs.push_back(path.substr(start));
            break;
        }
        segs.push_back(path.substr(start, end - start));
        start = end + 1;
    }
    return segs;
}

void HttpRouter::addRoute(HttpMethod method, const std::string& path, HttpHandler handler) {
    RouteEntry entry;
    entry.method = method;
    entry.path = path;
    entry.handler = handler;

    auto segViews = splitPathSegments(path);
    entry.segmentCount = segViews.size();
    entry.isParameterized = false;

    for (auto sv : segViews) {
        RouteSegment seg;
        if (!sv.empty() && sv.front() == ':') {
            seg.isParam = true;
            seg.paramName = std::string(sv.substr(1));
            entry.isParameterized = true;
        } else {
            seg.value = std::string(sv);
        }
        entry.segments.push_back(std::move(seg));
    }

    if (!entry.isParameterized) {
        auto mit = m_exactRoutes.find(method);
        if (mit != m_exactRoutes.end() && mit->second.count(path) != 0) {
            // Phase 2 (KMS-D-001): an exact route registered twice used to
            // silently shadow the first handler. Fail loudly instead so a
            // duplicate registration can never change API behaviour silently.
            std::fprintf(stderr,
                "[KMS][FATAL] Duplicate route registration: method=%d path=%s. "
                "Refusing to shadow the existing handler.\n",
                static_cast<int>(method), path.c_str());
            std::fflush(stderr);
            throw std::runtime_error(std::string("Duplicate route registration: ") + path);
        }
        m_exactRoutes[method][path] = handler;
    } else {
        for (const auto& existing : m_parameterizedRoutes) {
            if (existing.method == method && existing.path == path) {
                std::fprintf(stderr,
                    "[KMS][FATAL] Duplicate parameterized route registration: method=%d path=%s. "
                    "Refusing to shadow the existing handler.\n",
                    static_cast<int>(method), path.c_str());
                std::fflush(stderr);
                throw std::runtime_error(std::string("Duplicate route registration: ") + path);
            }
        }
        m_parameterizedRoutes.push_back(entry);
    }
    m_routes.push_back(std::move(entry));
}

void HttpRouter::addMiddleware(HttpMiddleware middleware) {
    m_middlewares.push_back(std::move(middleware));
}

bool HttpRouter::matchParameterized(const RouteEntry& entry, const std::vector<std::string_view>& reqSegs, std::map<std::string, std::string>& params) {
    if (entry.segmentCount != reqSegs.size()) return false;

    for (size_t i = 0; i < entry.segments.size(); ++i) {
        const auto& routeSeg = entry.segments[i];
        auto reqSeg = reqSegs[i];
        if (routeSeg.isParam) {
            params[routeSeg.paramName] = std::string(reqSeg);
        } else if (routeSeg.value != reqSeg) {
            return false;
        }
    }
    return true;
}

HttpResponse HttpRouter::route(const HttpRequest& request) const {
    std::string origin = request.getHeader("Origin");
    if (request.method == HttpMethod::Options) {
        return HttpResponse::forOptions(origin);
    }

    auto applyCorsWrap = [&origin](HttpResponse resp) {
        resp.applyCors(origin);
        return resp;
    };

    HttpRequest cleanReq = request;
    size_t qPos = cleanReq.path.find('?');
    if (qPos != std::string::npos) {
        std::string qStr = cleanReq.path.substr(qPos + 1);
        cleanReq.path = cleanReq.path.substr(0, qPos);
        if (cleanReq.queryParams.empty() && !qStr.empty()) {
            std::stringstream ss(qStr);
            std::string pair;
            while (std::getline(ss, pair, '&')) {
                if (pair.empty()) continue;
                auto eq = pair.find('=');
                if (eq != std::string::npos) {
                    cleanReq.queryParams[pair.substr(0, eq)] = pair.substr(eq + 1);
                } else {
                    cleanReq.queryParams[pair] = "";
                }
            }
        }
    }

    // Execute middleware chain
    for (const auto& mw : m_middlewares) {
        auto maybeEarlyResp = mw(cleanReq);
        if (maybeEarlyResp.has_value()) {
            return applyCorsWrap(maybeEarlyResp.value());
        }
    }

    // 1. Fast O(1) exact route lookup
    auto exactMapIt = m_exactRoutes.find(cleanReq.method);
    if (exactMapIt != m_exactRoutes.end()) {
        auto routeIt = exactMapIt->second.find(cleanReq.path);
        if (routeIt != exactMapIt->second.end()) {
            return applyCorsWrap(routeIt->second(cleanReq));
        }
    }

    // 2. Parameterized routes with fast segment count pre-rejection
    auto reqSegs = splitPathSegments(cleanReq.path);
    for (const auto& entry : m_parameterizedRoutes) {
        if (entry.method != cleanReq.method) continue;
        if (entry.segmentCount != reqSegs.size()) continue;

        std::map<std::string, std::string> params;
        if (matchParameterized(entry, reqSegs, params)) {
            HttpRequest enrichedReq = cleanReq;
            for (const auto& [k, v] : params) {
                enrichedReq.pathParams[k] = v;
            }
            return applyCorsWrap(entry.handler(enrichedReq));
        }
    }

    return applyCorsWrap(HttpResponse::error(404, "Endpoint not found: " + request.path));
}

} // namespace kms::server::http
