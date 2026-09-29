#pragma once

#include <string>
#include <string_view>
#include <map>
#include <sstream>
#include "core/serialization/JsonSerializer.hpp"

namespace kms::server::http {

struct HttpResponse {
    int statusCode{200};
    std::string statusText{"OK"};
    std::map<std::string, std::string> headers{
        {"Content-Type", "application/json; charset=utf-8"},
        {"Server", "KMS-Embedded-Server/1.0"},
        {"Access-Control-Allow-Origin", "*"},
        {"Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS"},
        {"Access-Control-Allow-Headers", "Content-Type, Authorization, X-Device-Token, X-Campus-Token"}
    };
    std::string body{};

    void applyCors(const std::string& requestOrigin = "") {
        if (!requestOrigin.empty()) {
            headers["Access-Control-Allow-Origin"] = requestOrigin;
            headers["Access-Control-Allow-Credentials"] = "true";
        } else {
            headers["Access-Control-Allow-Origin"] = "*";
        }
        headers["Access-Control-Allow-Methods"] = "GET, POST, PUT, DELETE, OPTIONS";
        headers["Access-Control-Allow-Headers"] = "Content-Type, Authorization, X-Device-Token, X-Campus-Token";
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

    static HttpResponse json(int code, const core::json::Value& jsonVal) {
        HttpResponse resp;
        resp.statusCode = code;
        resp.statusText = (code == 200) ? "OK" : (code == 201) ? "Created" : "Response";
        resp.headers["Content-Type"] = "application/json; charset=utf-8";
        resp.body = jsonVal.serialize();
        return resp;
    }

    static HttpResponse error(int code, std::string_view message) {
        HttpResponse resp;
        resp.statusCode = code;
        resp.statusText = (code == 400) ? "Bad Request" : (code == 401) ? "Unauthorized" : (code == 403) ? "Forbidden" : (code == 404) ? "Not Found" : "Internal Error";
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
        resp.statusText = "OK";
        resp.headers["Content-Type"] = "text/html; charset=utf-8";
        resp.body = std::string(htmlContent);
        return resp;
    }

    static HttpResponse raw(int code, const std::string& mimeType, std::string bodyData) {
        HttpResponse resp;
        resp.statusCode = code;
        resp.statusText = "OK";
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
