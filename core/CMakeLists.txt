cmake_minimum_required(VERSION 3.20)

add_library(kms_core STATIC
    common/Types.hpp
    common/Result.hpp
    common/Constants.hpp
    common/Uuid.hpp
    common/DateTime.hpp
    common/PathManager.hpp
    common/PathManager.cpp
    devices/DeviceInfo.hpp
    devices/DeviceCapabilities.hpp
    policies/PolicyModel.hpp
    networking/INetworkTransport.hpp
    networking/IServerDiscovery.hpp
    networking/IHeartbeatService.hpp
    networking/ProtocolMessages.hpp
    networking/SocketCompat.hpp
    networking/WinsockGuard.hpp
    networking/DirectScreenStream.hpp
    networking/DirectScreenStream.cpp
    authentication/IDeviceAuthenticator.hpp
    authentication/IUserAuthenticator.hpp
    authentication/UserRecord.hpp
    authentication/UserResponseDto.hpp
    authentication/UserResponseDto.cpp
    sessions/SessionState.hpp
    sessions/ClassRecord.hpp
    logging/ILogger.hpp
    logging/Logger.hpp
    logging/Logger.cpp
    serialization/JsonSerializer.hpp
    commands/CommandTypes.hpp
    security/CryptoUtils.hpp
    discovery/DiscoveryPacket.hpp
    monitoring/MonitoringTypes.hpp
)

target_include_directories(kms_core PUBLIC
    ${CMAKE_SOURCE_DIR}
    $<$<BOOL:${OpenSSL_FOUND}>:${OPENSSL_INCLUDE_DIR}>
)

if(OpenSSL_FOUND)
    target_link_libraries(kms_core PUBLIC
        OpenSSL::SSL
        OpenSSL::Crypto
    )
endif()

target_compile_features(kms_core PUBLIC cxx_std_20)


