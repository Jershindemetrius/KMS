#define _CRT_SECURE_NO_WARNINGS
#pragma once  #include "apps/kms-server/http/HttpRouter.hpp"  namespace kms::server::api {  class ApiController { public:     static void registerRoutes(http::HttpRouter& router); };  } // namespace kms::server::api
