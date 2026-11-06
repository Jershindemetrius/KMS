cmake_minimum_required(VERSION 3.20)

add_executable(kms_unit_tests
    unit/test_main.cpp
    unit/test_core_types.cpp
    unit/test_phase7_layout.cpp
    unit/test_agent_lifecycle.cpp
    unit/test_macos_screen_capture.cpp
    unit/test_macos_phase2.cpp
    unit/test_macos_phase3.cpp
    unit/test_macos_packaging.cpp
    unit/test_macos_phase5.cpp
    unit/test_security_negative.cpp
    unit/test_phase9_remote_commands.cpp
    unit/test_permissions.cpp
    unit/test_credential_store.cpp
    unit/test_app_restriction.cpp
    unit/test_app_restriction_simple.cpp
    integration/test_load_60_pcs.cpp
    integration/test_tls_transport.cpp
    integration/test_server_api.cpp
    integration/test_cross_platform_consistency.cpp
    integration/test_api_paths.cpp
    integration/test_api_contract_auth.cpp
    integration/test_offline_database.cpp
    integration/test_stress_screen_capture.cpp
    integration/test_stress_resources.cpp
    integration/test_security_boundaries.cpp
    integration/test_class_management.cpp
    integration/test_windows_threading_lifecycle.cpp
    integration/test_windows_remote_input_clipboard.cpp
    integration/test_windows_process_restriction_session_ui.cpp
    integration/test_network_multidevice_reliability.cpp
    integration/test_windows_security_lan_verification.cpp
    integration/test_windows_phase6_readiness.cpp
    integration/test_phase6_1_verification.cpp
    integration/test_phase7_pilot_verification.cpp
    integration/test_phase8_deployment_security.cpp
    integration/test_phase10_security_hardening.cpp
    integration/test_phase3_database.cpp
    integration/test_phase4_auth_workflow.cpp
    integration/test_phase5_admin_workflow.cpp
    integration/test_phase6_faculty_monitoring.cpp
    integration/test_phase1_stability.cpp
    integration/test_focus_view.cpp
    ../apps/kms-server/http/HttpRequest.hpp
    ../apps/kms-server/http/HttpResponse.hpp
    ../apps/kms-server/http/HttpRouter.hpp
    ../apps/kms-server/http/HttpRouter.cpp
    ../apps/kms-server/http/HttpServer.hpp
    ../apps/kms-server/http/HttpServer.cpp
    ../apps/kms-server/http/WebSocketServer.hpp
    ../apps/kms-server/http/WebSocketServer.cpp
    ../apps/kms-server/services/DeviceRegistryService.hpp
    ../apps/kms-server/services/DeviceRegistryService.cpp
    ../apps/kms-server/services/AuthService.hpp
    ../apps/kms-server/services/AuthService.cpp
    ../apps/kms-server/services/SessionCoordinatorService.hpp
    ../apps/kms-server/services/SessionCoordinatorService.cpp
    ../apps/kms-server/services/AuditService.hpp
    ../apps/kms-server/services/AuditService.cpp
    ../apps/kms-server/services/BulkImportService.hpp
    ../apps/kms-server/services/BulkImportService.cpp
    ../apps/kms-server/services/StreamSignalingService.hpp
    ../apps/kms-server/services/StreamSignalingService.cpp
    ../apps/kms-console/api/KmsApiClient.hpp
    ../apps/kms-console/api/KmsApiClient.cpp
    ../apps/kms-console/api/FrameRefreshManager.hpp
    ../apps/kms-console/api/FrameRefreshManager.cpp
    ../apps/kms-console/config/ConsoleConfig.hpp
    ../apps/kms-console/config/ConsoleConfig.cpp
    ../apps/kms-server/api/ApiController.hpp
    ../apps/kms-server/api/ApiController.cpp
    ../apps/kms-agent/services/AgentDiscoveryService.hpp
    ../apps/kms-agent/services/AgentDiscoveryService.cpp
    ../apps/kms-agent/services/AgentRegistrationService.hpp
    ../apps/kms-agent/services/AgentRegistrationService.cpp
    ../apps/kms-agent/services/AgentHeartbeatService.hpp
    ../apps/kms-agent/services/AgentHeartbeatService.cpp
    ../apps/kms-agent/services/AgentConnectionManager.hpp
    ../apps/kms-agent/services/AgentConnectionManager.cpp
    ../apps/kms-agent/services/AgentPolicyWatchdog.hpp
    ../apps/kms-agent/services/AgentPolicyWatchdog.cpp
    ../apps/kms-server/config/ServerConfig.hpp
    ../apps/kms-server/config/ServerConfig.cpp
    ../apps/kms-server/src/ServerApplication.hpp
    ../apps/kms-server/src/ServerApplication.cpp
    ../apps/kms-console/config/ConsoleConfig.hpp
    ../apps/kms-console/config/ConsoleConfig.cpp
    ../apps/kms-console/src/ConsoleApplication.hpp
    ../apps/kms-console/src/ConsoleApplication.cpp
    ../apps/kms-agent/src/AgentApplication.hpp
    ../apps/kms-agent/src/AgentApplication.cpp
)

target_include_directories(kms_unit_tests PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/apps/kms-server
    ${CMAKE_SOURCE_DIR}/apps/kms-agent
    ${CMAKE_SOURCE_DIR}/apps/kms-console
)

target_compile_definitions(kms_unit_tests PRIVATE
    KMS_TEST_NO_GUI=1
)

target_link_libraries(kms_unit_tests PRIVATE
    kms_core
    kms_platform
    kms_database
)

if(WIN32)
    target_link_libraries(kms_unit_tests PRIVATE
        ws2_32
        iphlpapi
        shell32
        psapi
        crypt32
        advapi32
    )
elseif(APPLE)
    target_link_libraries(kms_unit_tests PRIVATE
        "-framework CoreFoundation"
        "-framework SystemConfiguration"
    )
elseif(UNIX)
    find_package(Threads REQUIRED)
    target_link_libraries(kms_unit_tests PRIVATE
        Threads::Threads
    )
endif()

target_compile_features(kms_unit_tests PRIVATE cxx_std_20)

# Enable parallel PDB writes for MSVC to handle multiple compilation units
if(MSVC)
    target_compile_options(kms_unit_tests PRIVATE /FS)
endif()

add_test(NAME KMS_UnitTests COMMAND kms_unit_tests)

# Bound the single-binary suite so a hang fails instead of blocking CI forever.
# Use kms_unit_tests --suite=<name> (--list-suites) to bisect slow suites.
set_tests_properties(KMS_UnitTests PROPERTIES TIMEOUT 1200)

# Opt-in sanitizers for GCC/Clang (OFF by default; MSVC unaffected).
option(KMS_ENABLE_SANITIZERS "Enable AddressSanitizer/UBSan for kms_unit_tests (GCC/Clang only)" OFF)
if(KMS_ENABLE_SANITIZERS AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(kms_unit_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(kms_unit_tests PRIVATE -fsanitize=address,undefined)
endif()
