cmake_minimum_required(VERSION 3.20)

# kms-console: Native GUI client for KMS Server
# Does NOT initialize database, does NOT acquire authority lock
# Does NOT link against kms_database
# Pure API client connecting to remote KMS Server

set(CONSOLE_SOURCES
    src/main.cpp
    src/ConsoleApplication.hpp
    src/ConsoleApplication.cpp
    config/ConsoleConfig.hpp
    config/ConsoleConfig.cpp
    # Console API client (no server GUI dependency)
    api/KmsApiClient.hpp
    api/KmsApiClient.cpp
    api/FrameRefreshManager.hpp
    api/FrameRefreshManager.cpp
)

if(WIN32)
    set(RC_INPUT "${CMAKE_CURRENT_SOURCE_DIR}/kms_console.rc.in")
    set(RC_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/kms_console.rc")
    configure_file(${RC_INPUT} ${RC_OUTPUT} @ONLY)

    list(APPEND CONSOLE_SOURCES
        gui/NativeDesktopApp.hpp
        gui/NativeDesktopApp.cpp
        ${RC_OUTPUT}
    )
elseif(APPLE)
    enable_language(OBJCXX)
    list(APPEND CONSOLE_SOURCES
        gui/NativeDesktopApp.hpp
        gui/NativeDesktopApp_mac.mm
        gui/MacKmsApiClient.hpp
        gui/MacKmsApiClient.mm
    )
elseif(UNIX AND NOT APPLE)
    list(APPEND CONSOLE_SOURCES
        gui/LinuxNativeApp.hpp
        gui/LinuxNativeApp.cpp
    )
endif()

if(WIN32)
    add_executable(kms-console WIN32 ${CONSOLE_SOURCES})
else()
    add_executable(kms-console ${CONSOLE_SOURCES})
endif()

if(APPLE)
    set_target_properties(kms-console PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_GUI_IDENTIFIER "edu.karunya.kms.console"
        MACOSX_BUNDLE_BUNDLE_NAME "Karunya Monitoring System Console"
        MACOSX_BUNDLE_BUNDLE_VERSION "1.0.0"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "1.0.0"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/installer/macos/Info.plist"
    )
endif()

target_include_directories(kms-console PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    # Console API located locally
    ${CMAKE_CURRENT_SOURCE_DIR}/api
)

target_link_libraries(kms-console PRIVATE
    kms_core
    kms_platform
    # EXPLICITLY DO NOT LINK kms_database
    # Console is API-client only, never owns local authoritative database
)

if(OpenSSL_FOUND)
    target_link_libraries(kms-console PRIVATE
        OpenSSL::SSL
        OpenSSL::Crypto
    )
endif()

if(WIN32)
    target_link_libraries(kms-console PRIVATE
        ws2_32
        iphlpapi
        gdi32
        user32
        shell32
    )
elseif(APPLE)
    target_link_libraries(kms-console PRIVATE
        "-framework Cocoa"
        "-framework ScreenCaptureKit"
        "-framework CoreGraphics"
        "-framework ApplicationServices"
        "-framework CoreMedia"
        "-framework CoreVideo"
    )
elseif(UNIX AND NOT APPLE)
    find_package(X11)
    if(X11_FOUND)
        target_include_directories(kms-console PRIVATE ${X11_INCLUDE_DIR})
        target_link_libraries(kms-console PRIVATE ${X11_LIBRARIES})
        target_compile_definitions(kms-console PRIVATE HAVE_X11=1)
    endif()
endif()

target_compile_features(kms-console PRIVATE cxx_std_20)

# Mark this target as console/GUI-only (no database, no server logic)
set_target_properties(kms-console PROPERTIES
    COMMENT "KMS Console - API Client Only (No Database, No Server)"
)

# Explicitly verify console does NOT link to kms_database
# This is a build-time safety check to ensure console remains a pure API client
get_target_property(CONSOLE_LINK_LIBS kms-console LINK_LIBRARIES)
if(CONSOLE_LINK_LIBS MATCHES "kms_database")
    message(FATAL_ERROR "ARCHITECTURE VIOLATION: kms-console must not link against kms_database!")
endif()
