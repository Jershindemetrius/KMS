#pragma once

#include "HttpRequest.hpp"
#include "HttpResponse.hpp"
#include <string>

namespace kms::server::http {

class StaticFileHandler {
public:
    explicit StaticFileHandler(std::string basePath = "ui/portals");

    [[nodiscard]] HttpResponse serveFile(const HttpRequest& request) const;
    [[nodiscard]] static std::string getMimeType(std::string_view filePath);

private:
    std::string m_basePath;
};

} // namespace kms::server::http
