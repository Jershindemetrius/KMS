cmake_minimum_required(VERSION 3.20)

set(SERVER_SOURCES
    src/main.cpp
    src/ServerApplication.hpp
    src/ServerApplication.cpp
    config/ServerConfig.hpp
    config/ServerConfig.cpp
    http/HttpRequest.hpp
    http/HttpResponse.hpp
    http/HttpRouter.hpp
    http/HttpRouter.cpp
    http/HttpServer.hpp
    http/HttpServer.cpp
    http/WebSocketServer.hpp
    http/WebSocketServer.cpp
    services/DeviceRegistryService.hpp
    services/DeviceRegistryService.cpp
    services/AuthService.hpp
    services/AuthService.cpp
    services/SessionCoordinatorService.hpp
    services/SessionCoordinatorService.cpp
    services/AuditService.hpp
    services/AuditService.cpp
    services/BulkImportService.hpp
    services/BulkImportService.cpp
    services/StreamSignalingService.hpp
    services/StreamSignalingService.cpp
    api/ApiController.hpp
    api/ApiController.cpp
)

# KMS Server is now headless only
# GUI is moved to separate kms-console target
# Server does not include platform-specific GUI implementations

if(WIN32)
    set(RC_INPUT "${CMAKE_CURRENT_SOURCE_DIR}/kms_server.rc.in")
    set(RC_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/kms_server.rc")
    configure_file(${RC_INPUT} ${RC_OUTPUT} @ONLY)
    list(APPEND SERVER_SOURCES ${RC_OUTPUT})
endif()

if(WIN32)
    add_executable(kms-server WIN32 ${SERVER_SOURCES})
else()
    add_executable(kms-server ${SERVER_SOURCES})
endif()

target_include_directories(kms-server PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(kms-server PRIVATE
    kms_core
    kms_platform
    kms_database
)

if(OpenSSL_FOUND)
    target_link_libraries(kms-server PRIVATE
        OpenSSL::SSL
        OpenSSL::Crypto
    )
endif()

if(WIN32)
    target_link_libraries(kms-server PRIVATE
        ws2_32
        iphlpapi
    )
elseif(APPLE)
    # No GUI frameworks needed for headless server
elseif(UNIX AND NOT APPLE)
    # No GUI libraries needed for headless server
endif()

target_compile_features(kms-server PRIVATE cxx_std_20)

# Verify server DOES link to kms_database (as authoritative data owner)
get_target_property(SERVER_LINK_LIBS kms-server LINK_LIBRARIES)
if(NOT SERVER_LINK_LIBS MATCHES "kms_database")
    message(FATAL_ERROR "ARCHITECTURE VIOLATION: kms-server must link against kms_database!")
endif()
