cmake_minimum_required(VERSION 3.20)

add_executable(kms-agent
    src/main.cpp
    src/AgentApplication.hpp
    src/AgentApplication.cpp
    services/AgentDiscoveryService.hpp
    services/AgentDiscoveryService.cpp
    services/AgentRegistrationService.hpp
    services/AgentRegistrationService.cpp
    services/AgentHeartbeatService.hpp
    services/AgentHeartbeatService.cpp
    services/AgentConnectionManager.hpp
    services/AgentConnectionManager.cpp
    services/AgentPolicyWatchdog.hpp
    services/AgentPolicyWatchdog.cpp
)

target_include_directories(kms-agent PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(kms-agent PRIVATE
    kms_core
    kms_platform
)

if(WIN32)
    target_link_libraries(kms-agent PRIVATE
        ws2_32
        iphlpapi
    )
endif()

target_compile_features(kms-agent PRIVATE cxx_std_20)
