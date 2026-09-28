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
    http/StaticFileHandler.hpp
    http/StaticFileHandler.cpp
    http/HttpServer.hpp
    http/HttpServer.cpp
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
    services/MasterDiscoveryBroadcaster.hpp
    services/MasterDiscoveryBroadcaster.cpp
    services/PeerSyncService.hpp
    services/PeerSyncService.cpp
    api/ApiController.hpp
    api/ApiController.cpp
)

if(WIN32)
    set(RC_INPUT "${CMAKE_CURRENT_SOURCE_DIR}/kms_server.rc.in")
    set(RC_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/kms_server.rc")
    configure_file(${RC_INPUT} ${RC_OUTPUT} @ONLY)

    list(APPEND SERVER_SOURCES
        gui/NativeDesktopApp.hpp
        gui/NativeDesktopApp.cpp
        ${RC_OUTPUT}
    )
elseif(APPLE)
    enable_language(OBJCXX)
    list(APPEND SERVER_SOURCES
        gui/NativeDesktopApp.hpp
        gui/NativeDesktopApp_mac.mm
        gui/MacKmsApiClient.hpp
        gui/MacKmsApiClient.mm
    )
elseif(UNIX AND NOT APPLE)
    list(APPEND SERVER_SOURCES
        gui/LinuxNativeApp.hpp
        gui/LinuxNativeApp.cpp
    )
endif()

if(WIN32)
    add_executable(kms-server WIN32 ${SERVER_SOURCES})
else()
    add_executable(kms-server ${SERVER_SOURCES})
endif()

if(APPLE)
    set_target_properties(kms-server PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_GUI_IDENTIFIER "edu.karunya.kms"
        MACOSX_BUNDLE_BUNDLE_NAME "Karunya Monitoring System"
        MACOSX_BUNDLE_BUNDLE_VERSION "1.0.0"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "1.0.0"
    )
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

if(WIN32)
    target_link_libraries(kms-server PRIVATE
        ws2_32
        iphlpapi
        gdi32
        user32
        shell32
    )
elseif(APPLE)
    target_link_libraries(kms-server PRIVATE
        "-framework Cocoa"
    )
elseif(UNIX AND NOT APPLE)
    find_package(X11)
    if(X11_FOUND)
        target_include_directories(kms-server PRIVATE ${X11_INCLUDE_DIR})
        target_link_libraries(kms-server PRIVATE ${X11_LIBRARIES})
        target_compile_definitions(kms-server PRIVATE HAVE_X11=1)
    endif()
endif()

target_compile_features(kms-server PRIVATE cxx_std_20)
