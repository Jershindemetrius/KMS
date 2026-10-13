cmake_minimum_required(VERSION 3.20)

add_executable(kms-certgen
    src/certgen/main.cpp
)

target_include_directories(kms-certgen PRIVATE
    ${CMAKE_SOURCE_DIR}
)

target_link_libraries(kms-certgen PRIVATE
    kms_core
    $<$<PLATFORM_ID:Windows>:crypt32>
    $<$<PLATFORM_ID:Windows>:advapi32>
)

target_compile_features(kms-certgen PRIVATE cxx_std_20)

if(WIN32)
    # 1. Uninstaller Wizard
    set(UNINST_RC_INPUT "${CMAKE_CURRENT_SOURCE_DIR}/src/uninstaller/uninstaller_resources.rc.in")
    set(UNINST_RC_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/uninstaller_resources.rc")
    configure_file(${UNINST_RC_INPUT} ${UNINST_RC_OUTPUT} @ONLY)

    add_executable(kms-uninstall WIN32
        src/uninstaller/main.cpp
        ${UNINST_RC_OUTPUT}
    )

    target_include_directories(kms-uninstall PRIVATE
        ${CMAKE_SOURCE_DIR}
    )

    target_link_libraries(kms-uninstall PRIVATE
        comctl32
        shell32
        ole32
        user32
        gdi32
        advapi32
    )

    set_target_properties(kms-uninstall PROPERTIES
        LINK_FLAGS "/MANIFESTUAC:\"level='requireAdministrator' uiAccess='false'\""
    )

    target_compile_features(kms-uninstall PRIVATE cxx_std_20)

    # 2. Setup Installer Wizard with Embedded Payloads
    set(RC_INPUT "${CMAKE_CURRENT_SOURCE_DIR}/src/installer/setup_resources.rc.in")
    set(RC_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/setup_resources.rc")

    if(MSVC_IDE OR CMAKE_CONFIGURATION_TYPES)
        set(CONFIG_SUBDIR "Debug")
        if(CMAKE_BUILD_TYPE)
            set(CONFIG_SUBDIR "${CMAKE_BUILD_TYPE}")
        endif()
        set(SERVER_EXE_PATH "${CMAKE_BINARY_DIR}/apps/kms-server/${CONFIG_SUBDIR}/kms-server.exe")
        set(CONSOLE_EXE_PATH "${CMAKE_BINARY_DIR}/apps/kms-console/${CONFIG_SUBDIR}/kms-console.exe")
        set(AGENT_EXE_PATH "${CMAKE_BINARY_DIR}/apps/kms-agent/${CONFIG_SUBDIR}/kms-agent.exe")
        set(CERTGEN_EXE_PATH "${CMAKE_BINARY_DIR}/apps/kms-tools/${CONFIG_SUBDIR}/kms-certgen.exe")
        set(UNINSTALL_EXE_PATH "${CMAKE_BINARY_DIR}/apps/kms-tools/${CONFIG_SUBDIR}/kms-uninstall.exe")
    else()
        set(SERVER_EXE_PATH "${CMAKE_BINARY_DIR}/apps/kms-server/kms-server.exe")
        set(CONSOLE_EXE_PATH "${CMAKE_BINARY_DIR}/apps/kms-console/kms-console.exe")
        set(AGENT_EXE_PATH "${CMAKE_BINARY_DIR}/apps/kms-agent/kms-agent.exe")
        set(CERTGEN_EXE_PATH "${CMAKE_BINARY_DIR}/apps/kms-tools/kms-certgen.exe")
        set(UNINSTALL_EXE_PATH "${CMAKE_BINARY_DIR}/apps/kms-tools/kms-uninstall.exe")
    endif()

    configure_file(${RC_INPUT} ${RC_OUTPUT} @ONLY)

    set_source_files_properties(${RC_OUTPUT} PROPERTIES
        OBJECT_DEPENDS "${SERVER_EXE_PATH};${CONSOLE_EXE_PATH};${AGENT_EXE_PATH};${CERTGEN_EXE_PATH};${UNINSTALL_EXE_PATH};${CMAKE_CURRENT_SOURCE_DIR}/src/installer/main.cpp"
    )

    add_executable(kms-setup WIN32
        src/installer/main.cpp
        ${RC_OUTPUT}
    )

    add_dependencies(kms-setup kms-server kms-console kms-agent kms-certgen kms-uninstall)

    target_include_directories(kms-setup PRIVATE
        ${CMAKE_SOURCE_DIR}
    )

    target_link_libraries(kms-setup PRIVATE
        comctl32
        shell32
        ole32
        user32
        gdi32
        advapi32
        ws2_32
    )

    set_target_properties(kms-setup PROPERTIES
        LINK_FLAGS "/MANIFESTUAC:\"level='requireAdministrator' uiAccess='false'\""
    )

    target_compile_features(kms-setup PRIVATE cxx_std_20)
endif()
