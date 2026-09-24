#pragma once

#include "HttpRouter.hpp"

namespace kms::server::http {

class WebPortalController {
public:
    static void registerRoutes(HttpRouter& router);

    static std::string getPortalHubHtml();
    static std::string getDesktopAppHtml();
    static std::string getStudentPortalHtml();
    static std::string getFacultyPortalHtml();
    static std::string getAdminPortalHtml();
    static std::string getLoginPortalHtml();
};

} // namespace kms::server::http
