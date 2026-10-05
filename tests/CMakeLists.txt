cmake_minimum_required(VERSION 3.20)

add_executable(kms_unit_tests
    unit/test_main.cpp
    unit/test_core_types.cpp
    unit/test_agent_lifecycle.cpp
    unit/test_security_negative.cpp
    integration/test_server_api.cpp
    integration/test_load_60_pcs.cpp
    integration/test_cross_platform_consistency.cpp
    integration/test_api_paths.cpp
    integration/test_offline_database.cpp
    integration/test_stress_screen_capture.cpp
    integration/test_stress_resources.cpp
    integration/test_security_boundaries.cpp
    ../apps/kms-server/http/HttpRequest.hpp
    ../apps/kms-server/http/HttpResponse.hpp
    ../apps/kms-server/http/HttpRouter.hpp
    ../apps/kms-server/http/HttpRouter.cpp
    ../apps/kms-server/http/HttpServer.hpp
    ../apps/kms-server/http/HttpServer.cpp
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
    ../apps/kms-server/gui/KmsApiClient.hpp
    ../apps/kms-server/gui/KmsApiClient.cpp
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
)

target_include_directories(kms_unit_tests PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/apps/kms-server
    ${CMAKE_SOURCE_DIR}/apps/kms-agent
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
    )
elseif(APPLE)
    target_link_libraries(kms_unit_tests PRIVATE
        "-framework CoreFoundation"
        "-framework SystemConfiguration"
    )
endif()

target_compile_features(kms_unit_tests PRIVATE cxx_std_20)

add_test(NAME KMS_UnitTests COMMAND kms_unit_tests)
