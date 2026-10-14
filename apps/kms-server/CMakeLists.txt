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

# DEPLOYMENT: Bundle PostgreSQL runtime DLLs for portable deployment on clean systems
if(PostgreSQL_FOUND AND WIN32)
    # Determine the directory containing libpq.dll
    get_filename_component(PQ_LIB_DIR "${PostgreSQL_LIBRARIES}" DIRECTORY)
    
    # Try lib directory first, then check bin directory
    if(EXISTS "${PQ_LIB_DIR}/libpq.dll")
        set(PQ_DLL_DIR "${PQ_LIB_DIR}")
    elseif(EXISTS "${PQ_LIB_DIR}/../bin/libpq.dll")
        set(PQ_DLL_DIR "${PQ_LIB_DIR}/../bin")
        # Normalize the path
        get_filename_component(PQ_DLL_DIR "${PQ_DLL_DIR}" ABSOLUTE)
    else()
        set(PQ_DLL_DIR "")
    endif()
    
    if(PQ_DLL_DIR)
        # Copy libpq.dll to the executable directory after build
        add_custom_command(TARGET kms-server POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                "${PQ_DLL_DIR}/libpq.dll"
                "$<TARGET_FILE_DIR:kms-server>/libpq.dll"
            VERBATIM
            COMMENT "[KMS] Copying libpq.dll for deployment"
        )
        
        # Copy OpenSSL dependencies if they exist in the same directory
        if(EXISTS "${PQ_DLL_DIR}/libssl-3-x64.dll")
            add_custom_command(TARGET kms-server POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy
                    "${PQ_DLL_DIR}/libssl-3-x64.dll"
                    "$<TARGET_FILE_DIR:kms-server>/libssl-3-x64.dll"
                VERBATIM
                COMMENT "[KMS] Copying libssl-3-x64.dll for deployment"
            )
        endif()
        
        if(EXISTS "${PQ_DLL_DIR}/libcrypto-3-x64.dll")
            add_custom_command(TARGET kms-server POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy
                    "${PQ_DLL_DIR}/libcrypto-3-x64.dll"
                    "$<TARGET_FILE_DIR:kms-server>/libcrypto-3-x64.dll"
                VERBATIM
                COMMENT "[KMS] Copying libcrypto-3-x64.dll for deployment"
            )
        endif()
        
        message(STATUS "[KMS] DLL bundling configured for portable deployment: ${PQ_DLL_DIR}")
    endif()
endif()

# Verify server DOES link to kms_database (as authoritative data owner)
get_target_property(SERVER_LINK_LIBS kms-server LINK_LIBRARIES)
if(NOT SERVER_LINK_LIBS MATCHES "kms_database")
    message(FATAL_ERROR "ARCHITECTURE VIOLATION: kms-server must link against kms_database!")
endif()
