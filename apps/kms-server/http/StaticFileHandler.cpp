#include "StaticFileHandler.hpp"
#include "core/logging/Logger.hpp"
#include <fstream>
#include <sstream>
#include <filesystem>
#include <vector>

namespace kms::server::http {

StaticFileHandler::StaticFileHandler(std::string basePath)
    : m_basePath(std::move(basePath))
{
}

std::string StaticFileHandler::getMimeType(std::string_view filePath) {
    if (filePath.ends_with(".html") || filePath.ends_with(".htm")) return "text/html; charset=utf-8";
    if (filePath.ends_with(".css")) return "text/css; charset=utf-8";
    if (filePath.ends_with(".js") || filePath.ends_with(".mjs")) return "application/javascript; charset=utf-8";
    if (filePath.ends_with(".json")) return "application/json; charset=utf-8";
    if (filePath.ends_with(".svg")) return "image/svg+xml";
    if (filePath.ends_with(".png")) return "image/png";
    if (filePath.ends_with(".jpg") || filePath.ends_with(".jpeg")) return "image/jpeg";
    if (filePath.ends_with(".webp")) return "image/webp";
    if (filePath.ends_with(".ico")) return "image/x-icon";
    if (filePath.ends_with(".woff2")) return "font/woff2";
    if (filePath.ends_with(".woff")) return "font/woff";
    if (filePath.ends_with(".ttf")) return "font/ttf";
    return "application/octet-stream";
}

HttpResponse StaticFileHandler::serveFile(const HttpRequest& request) const {
    std::filesystem::path base = std::filesystem::weakly_canonical(m_basePath);
    std::filesystem::path relPath = request.path.starts_with('/') ? request.path.substr(1) : request.path;
    std::filesystem::path fullPath = std::filesystem::weakly_canonical(base / relPath);

    // Security: Prevent path traversal exploits outside the base assets directory
    std::string baseStr = base.string();
    std::string fullStr = fullPath.string();
    if (!fullStr.starts_with(baseStr)) {
        return HttpResponse::error(403, "Forbidden: Path traversal attempt blocked");
    }

    if (!std::filesystem::exists(fullPath) || std::filesystem::is_directory(fullPath)) {
        return HttpResponse::error(404, "KMS Native Server: Route not found (" + request.path + ")");
    }

    std::ifstream file(fullPath, std::ios::binary);
    if (!file.is_open()) {
        return HttpResponse::error(404, "Asset not found: " + request.path);
    }

    std::stringstream buffer;
    buffer << file.rdbuf();
    std::string content = buffer.str();
    std::string mime = getMimeType(fullPath.string());

    return HttpResponse::raw(200, mime, std::move(content));
}

} // namespace kms::server::http
