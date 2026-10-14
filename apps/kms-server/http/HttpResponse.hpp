#pragma once

#include <string>
#include <string_view>
#include <map>
#include <sstream>
#include <cstdlib>
#include "core/serialization/JsonSerializer.hpp"

namespace kms::server::http {

struct HttpResponse {
    int statusCode{200};
    std::string statusText{"OK"};
    std::map<std::string, std::string> headers{
        {"Content-Type", "application/json; charset=utf-8"},
        {"Server", "KMS-Embedded-Server/1.0"}
    };
    std::string body{};

    // Phase 10: CORS origin reflection is allowlisted. An empty allowlist emits
    // no CORS headers (same-origin only). Configure KMS_CORS_ALLOWED_ORIGINS as
    // a comma-separated list of exact origins (e.g. "https://console.kms.local").
    // Reflecting an arbitrary Origin with Allow-Credentials:true would let any
    // site read credentialed API responses.
    void applyCors(const std::string& requestOrigin = "") {
        if (requestOrigin.empty() || requestOrigin == "null") return;
        const char* allowEnv = std::getenv("KMS_CORS_ALLOWED_ORIGINS");
        std::string allowList = allowEnv ? std::string(allowEnv) : "";
        bool allowed = false;
        size_t pos = 0;
        while (pos < allowList.size()) {
            size_t comma = allowList.find(',', pos);
            std::string entry = allowList.substr(pos, (comma == std::string::npos) ? std::string::npos : comma - pos);
            size_t b = entry.find_first_not_of(" \t\r\n");
            size_t e = entry.find_last_not_of(" \t\r\n");
            if (b != std::string::npos) {
                entry = entry.substr(b, e - b + 1);
                if (entry == requestOrigin) { allowed = true; break; }
            }
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
        if (!allowed) return;
        headers["Access-Control-Allow-Origin"] = requestOrigin;
            headers["Access-Control-Allow-Credentials"] = "true";
            headers["Access-Control-Allow-Methods"] = "GET, POST, PUT, DELETE, OPTIONS";
            headers["Access-Control-Allow-Headers"] = "Content-Type, Authorization, X-Device-Token, X-Campus-Token";
            headers["Vary"] = "Origin";
        }
    }

    static HttpResponse forOptions(const std::string& requestOrigin = "") {
        HttpResponse resp;
        resp.statusCode = 204;
        resp.statusText = "No Content";
        resp.headers.erase("Content-Type");
        resp.applyCors(requestOrigin);
        resp.headers["Access-Control-Max-Age"] = "86400";
        return resp;
    }

    static HttpResponse ok(const core::json::Value& jsonVal) {
        HttpResponse resp;
        resp.statusCode = 200;
        resp.statusText = "OK";
        resp.headers["Content-Type"] = "application/json; charset=utf-8";
        resp.body = jsonVal.serialize();
        return resp;
    }

    // Canonical HTTP reason phrases (Phase 2, KMS-D-007). Every status code
    // the server emits must carry its correct reason phrase so strict HTTP
    // clients and proxies classify responses properly.
    static const char* reasonPhrase(int code) {
        switch (code) {
            case 200: return "OK";
            case 201: return "Created";
            case 204: return "No Content";
            case 304: return "Not Modified";
            case 400: return "Bad Request";
            case 401: return "Unauthorized";
            case 403: return "Forbidden";
            case 404: return "Not Found";
            case 409: return "Conflict";
            case 413: return "Content Too Large";
            case 415: return "Unsupported Media Type";
            case 429: return "Too Many Requests";
            case 500: return "Internal Server Error";
            default: return (code >= 200 && code < 300) ? "OK" : "Response";
        }
    }

    static HttpResponse json(int code, const core::json::Value& jsonVal) {
        HttpResponse resp;
        resp.statusCode = code;
        resp.statusText = reasonPhrase(code);
        resp.headers["Content-Type"] = "application/json; charset=utf-8";
        resp.body = jsonVal.serialize();
        return resp;
    }

    static HttpResponse error(int code, std::string_view message) {
        HttpResponse resp;
        resp.statusCode = code;
        resp.statusText = reasonPhrase(code);
        resp.headers["Content-Type"] = "application/json; charset=utf-8";
        
        core::json::Value errObj(core::json::Object{});
        errObj["error"] = true;
        errObj["status"] = code;
        errObj["message"] = std::string(message);
        resp.body = errObj.serialize();
        return resp;
    }

    static HttpResponse html(int code, std::string_view htmlContent) {
        HttpResponse resp;
        resp.statusCode = code;
        resp.statusText = reasonPhrase(code);
        resp.headers["Content-Type"] = "text/html; charset=utf-8";
        resp.body = std::string(htmlContent);
        return resp;
    }

    static HttpResponse raw(int code, const std::string& mimeType, std::string bodyData) {
        HttpResponse resp;
        resp.statusCode = code;
        resp.statusText = reasonPhrase(code);
        resp.headers["Content-Type"] = mimeType;
        resp.body = std::move(bodyData);
        return resp;
    }

    [[nodiscard]] std::string serializeToString() const {
        std::stringstream ss;
        ss << "HTTP/1.1 " << statusCode << " " << statusText << "\r\n";
        for (const auto& [k, v] : headers) {
            ss << k << ": " << v << "\r\n";
        }
        ss << "Content-Length: " << body.size() << "\r\n";
        ss << "Connection: close\r\n\r\n";
        ss << body;
        return ss.str();
    }
};

} // namespace kms::server::http
