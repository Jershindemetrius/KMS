cmake_minimum_required(VERSION 3.20)

project(KMS
    VERSION 1.0.0
    DESCRIPTION "Karunya Monitoring System - University Laboratory Management Platform"
    LANGUAGES C CXX
)

if(WIN32)
    enable_language(RC)
endif()

# Enforce C++20 standard across all targets
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Enable Hot Reload & standard debug formats for MSVC
if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<IF:$<AND:$<C_COMPILER_ID:MSVC>,$<CXX_COMPILER_ID:MSVC>>,$<$<CONFIG:Debug,RelWithDebInfo>:EditAndContinue>,$<$<CONFIG:Debug,RelWithDebInfo>:ProgramDatabase>>")
endif()

# Global Warning Level, PDB Symbol Generation, and Static Runtime Configuration (/MT for zero DLL dependencies)
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/W4 /permissive- /utf-8 /Zi)
    add_link_options(/DEBUG /OPT:REF /OPT:ICF)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# Global Options
option(KMS_BUILD_TESTS "Build KMS unit and integration tests" ON)

# Required OpenSSL for TLS/HTTPS transport
if(WIN32 AND NOT OPENSSL_ROOT_DIR)
    if(EXISTS "${CMAKE_SOURCE_DIR}/vcpkg/installed/x64-windows")
        set(OPENSSL_ROOT_DIR "${CMAKE_SOURCE_DIR}/vcpkg/installed/x64-windows")
    endif()
endif()
find_package(OpenSSL)
if(OpenSSL_FOUND)
    include_directories(${OPENSSL_INCLUDE_DIR})
    message(STATUS "[KMS] OpenSSL found: ${OPENSSL_VERSION}")
    add_compile_definitions(OPENSSL_FOUND=1)
else()
    message(WARNING "[KMS] OpenSSL not found - vcpkg is still building. Once vcpkg finishes and populates packages/, reconfigure CMake.")
endif()


# PostgreSQL 16 Integration for Production Persistence
set(PostgreSQL_ADDITIONAL_VERSIONS "16" "15" "14")
find_package(PostgreSQL QUIET)
if(NOT PostgreSQL_FOUND AND WIN32)
    if(EXISTS "C:/Program Files/PostgreSQL/16/include/libpq-fe.h")
        set(PostgreSQL_INCLUDE_DIRS "C:/Program Files/PostgreSQL/16/include")
        set(PostgreSQL_LIBRARIES "C:/Program Files/PostgreSQL/16/lib/libpq.lib")
        set(PostgreSQL_FOUND TRUE)
    endif()
endif()

if(PostgreSQL_FOUND)
    message(STATUS "[KMS] PostgreSQL found: ${PostgreSQL_LIBRARIES}")
    add_compile_definitions(KMS_POSTGRES_SUPPORT=1)
    
    # Store PostgreSQL_LIBRARIES for later use in DLL copy logic
    set(KMS_POSTGRES_LIBRARIES "${PostgreSQL_LIBRARIES}" CACHE INTERNAL "PostgreSQL library path for DLL extraction")
else()
    message(STATUS "[KMS] PostgreSQL not found - build will proceed without native libpq runtime")
endif()

# Optional Qt6 search with status reporting
find_package(Qt6 6.2 COMPONENTS Core Network Sql QUIET)
if(Qt6_FOUND)
    message(STATUS "[KMS] Qt6 found: ${Qt6_DIR}")
else()
    message(STATUS "[KMS] Qt6 not found in default paths - using modern C++20 fallback modules for Phase 0")
endif()



# Include Core Components
add_subdirectory(core)
add_subdirectory(platform)
add_subdirectory(database)

# Include Applications
add_subdirectory(apps/kms-server)
add_subdirectory(apps/kms-console)
add_subdirectory(apps/kms-agent)
add_subdirectory(apps/kms-tools)

# Include Tests
if(KMS_BUILD_TESTS)
    include(CTest)
    add_subdirectory(tests)
endif()

# ==========================================
# Copy PostgreSQL Runtime DLLs (libpq + dependencies)
# ==========================================
# NOTE: This must come AFTER all targets (kms-server, etc.) are created
if(PostgreSQL_FOUND AND WIN32)
    # Determine the directory containing libpq.dll
    # PostgreSQL_LIBRARIES resolves to the .lib file; extract the directory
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
        message(WARNING "[KMS] libpq.dll not found. DLL bundling will be skipped. Expected locations: ${PQ_LIB_DIR}/libpq.dll or ${PQ_LIB_DIR}/../bin/libpq.dll")
    endif()
    
    if(PQ_DLL_DIR)
        message(STATUS "[KMS] PostgreSQL DLL directory detected: ${PQ_DLL_DIR}")
        
        # Add post-build commands to copy DLLs to kms-server executable output directory
        if(TARGET kms-server)
            add_custom_command(TARGET kms-server POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E echo "[KMS] Bundling PostgreSQL runtime DLLs..."
            )
            add_custom_command(TARGET kms-server POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy
                    "${PQ_DLL_DIR}/libpq.dll"
                    "$<TARGET_FILE_DIR:kms-server>/libpq.dll"
                VERBATIM
                COMMENT "[KMS] Copying libpq.dll"
            )
            
            # Copy OpenSSL dependencies if they exist in the same directory
            if(EXISTS "${PQ_DLL_DIR}/libssl-3-x64.dll")
                add_custom_command(TARGET kms-server POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy
                        "${PQ_DLL_DIR}/libssl-3-x64.dll"
                        "$<TARGET_FILE_DIR:kms-server>/libssl-3-x64.dll"
                    VERBATIM
                    COMMENT "[KMS] Copying libssl-3-x64.dll"
                )
            endif()
            
            if(EXISTS "${PQ_DLL_DIR}/libcrypto-3-x64.dll")
                add_custom_command(TARGET kms-server POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy
                        "${PQ_DLL_DIR}/libcrypto-3-x64.dll"
                        "$<TARGET_FILE_DIR:kms-server>/libcrypto-3-x64.dll"
                    VERBATIM
                    COMMENT "[KMS] Copying libcrypto-3-x64.dll"
                )
            endif()
            
            message(STATUS "[KMS] Post-build DLL copy configured for kms-server")
        endif()
    endif()
endif()

# ==========================================
# Packaging & Installation Configuration (Like VS Code)
# ==========================================
install(TARGETS kms-server kms-console kms-agent kms-certgen
    RUNTIME DESTINATION bin
    BUNDLE DESTINATION Applications
)
if(TARGET kms-uninstall)
    install(TARGETS kms-uninstall RUNTIME DESTINATION bin)
endif()
if(TARGET kms-setup)
    install(TARGETS kms-setup RUNTIME DESTINATION bin)
endif()

# Install PostgreSQL runtime DLLs alongside executables (for clean system deployment)
if(PostgreSQL_FOUND AND WIN32)
    get_filename_component(PQ_LIB_DIR "${PostgreSQL_LIBRARIES}" DIRECTORY)
    
    # Try lib directory first, then check bin directory
    if(EXISTS "${PQ_LIB_DIR}/libpq.dll")
        set(PQ_DLL_DIR "${PQ_LIB_DIR}")
    elseif(EXISTS "${PQ_LIB_DIR}/../bin/libpq.dll")
        set(PQ_DLL_DIR "${PQ_LIB_DIR}/../bin")
        # Normalize the path
        get_filename_component(PQ_DLL_DIR "${PQ_DLL_DIR}" ABSOLUTE)
    endif()
    
    if(PQ_DLL_DIR AND EXISTS "${PQ_DLL_DIR}/libpq.dll")
        install(FILES "${PQ_DLL_DIR}/libpq.dll"
                DESTINATION bin
                COMPONENT kms_runtime)
        message(STATUS "[KMS] libpq.dll will be installed to bin/")
        
        # Also install OpenSSL dependencies if present
        if(EXISTS "${PQ_DLL_DIR}/libssl-3-x64.dll")
            install(FILES "${PQ_DLL_DIR}/libssl-3-x64.dll"
                    DESTINATION bin
                    COMPONENT kms_runtime)
        endif()
        if(EXISTS "${PQ_DLL_DIR}/libcrypto-3-x64.dll")
            install(FILES "${PQ_DLL_DIR}/libcrypto-3-x64.dll"
                    DESTINATION bin
                    COMPONENT kms_runtime)
        endif()
    endif()
endif()


install(FILES README.md
    DESTINATION share/kms
)

# CPack configuration
set(CPACK_PACKAGE_NAME "KMS")
set(CPACK_PACKAGE_VENDOR "Karunya Institute of Technology and Sciences")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Karunya Monitoring System - Enterprise Laboratory Management & Academic Security Platform")
set(CPACK_PACKAGE_VERSION_MAJOR 1)
set(CPACK_PACKAGE_VERSION_MINOR 0)
set(CPACK_PACKAGE_VERSION_PATCH 0)
set(CPACK_PACKAGE_VERSION "1.0.0")
set(CPACK_PACKAGE_CONTACT "support@karunya.edu")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://www.karunya.edu")

# Platform-specific packaging
if(WIN32)
    set(CPACK_GENERATOR "ZIP;NSIS")
    set(CPACK_NSIS_DISPLAY_NAME "Karunya Monitoring System")
    set(CPACK_NSIS_PACKAGE_NAME "KMS")
    set(CPACK_NSIS_HELP_LINK "https://www.karunya.edu")
    set(CPACK_NSIS_URL_INFO_ABOUT "https://www.karunya.edu")
    set(CPACK_NSIS_CONTACT "admin@karunya.edu")
    set(CPACK_NSIS_MODIFY_PATH ON)
    set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
    set(CPACK_NSIS_MENU_LINKS
        "bin/kms-server.exe" "Karunya Monitoring System"
        "bin/kms-agent.exe" "KMS Workstation Agent"
    )
elseif(APPLE)
    set(CPACK_GENERATOR "DragNDrop;TGZ")
    set(CPACK_DMG_VOLUME_NAME "Karunya Monitoring System")
elseif(UNIX)
    set(CPACK_GENERATOR "DEB;RPM;TGZ")
    set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Karunya IT Services <support@karunya.edu>")
    set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
    set(CPACK_DEBIAN_PACKAGE_DEPENDS "libc6 (>= 2.31), libstdc++6 (>= 10)")
    set(CPACK_RPM_PACKAGE_LICENSE "Proprietary")
    set(CPACK_RPM_PACKAGE_GROUP "Applications/System")
endif()

include(CPack)
