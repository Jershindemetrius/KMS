cmake_minimum_required(VERSION 3.20)

set(AGENT_SOURCES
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

if(WIN32)
    set(RC_INPUT "${CMAKE_CURRENT_SOURCE_DIR}/kms_agent.rc.in")
    set(RC_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/kms_agent.rc")
    configure_file(${RC_INPUT} ${RC_OUTPUT} @ONLY)
    list(APPEND AGENT_SOURCES ${RC_OUTPUT})
endif()

add_executable(kms-agent ${AGENT_SOURCES})

target_include_directories(kms-agent PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(kms-agent PRIVATE
    kms_core
    kms_platform
)

if(OpenSSL_FOUND)
    target_link_libraries(kms-agent PRIVATE
        OpenSSL::SSL
        OpenSSL::Crypto
    )
endif()

if(WIN32)
    target_link_libraries(kms-agent PRIVATE
        ws2_32
        iphlpapi
    )
endif()

target_compile_features(kms-agent PRIVATE cxx_std_20)

# Explicitly verify agent does NOT link to kms_database, PostgreSQL, or libpq
# This is a build-time safety check to ensure student agent remains a pure API client
get_target_property(AGENT_LINK_LIBS kms-agent LINK_LIBRARIES)
if(AGENT_LINK_LIBS MATCHES "kms_database|PostgreSQL|libpq")
    message(FATAL_ERROR "ARCHITECTURE VIOLATION: kms-agent must not link against database libraries!")
endif()
