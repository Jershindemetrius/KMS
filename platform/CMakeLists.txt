cmake_minimum_required(VERSION 3.20)

set(PLATFORM_SOURCES
    interface/PlatformFactory.hpp
    interface/IScreenCapture.hpp
    interface/IRemoteInput.hpp
    interface/IClipboardControl.hpp
    interface/IAppRestriction.hpp
    interface/ISystemInfo.hpp
    interface/IProcessManager.hpp
    interface/IPermissions.hpp
    interface/ISessionManager.hpp
)

if(WIN32)
    list(APPEND PLATFORM_SOURCES
        windows/WindowsPlatformFactory.cpp
        windows/WindowsSystemInfo.hpp
        windows/WindowsSystemInfo.cpp
        windows/WindowsScreenCapture.hpp
        windows/WindowsScreenCapture.cpp
        windows/WindowsRemoteInput.hpp
        windows/WindowsRemoteInput.cpp
        windows/WindowsClipboardControl.hpp
        windows/WindowsClipboardControl.cpp
        windows/WindowsAppRestriction.hpp
        windows/WindowsAppRestriction.cpp
        windows/WindowsProcessManager.hpp
        windows/WindowsProcessManager.cpp
        windows/WindowsSessionManager.hpp
        windows/WindowsSessionManager.cpp
    )
elseif(APPLE)
    list(APPEND PLATFORM_SOURCES
        macos/MacOSPlatformFactory.cpp
        macos/MacOSPlatformImplementations.hpp
        macos/MacOSPlatformImplementations.cpp
    )
elseif(UNIX)
    list(APPEND PLATFORM_SOURCES
        linux/LinuxPlatformFactory.cpp
        linux/LinuxPlatformImplementations.hpp
        linux/LinuxPlatformImplementations.cpp
    )
endif()

add_library(kms_platform STATIC ${PLATFORM_SOURCES})

target_include_directories(kms_platform PUBLIC
    ${CMAKE_SOURCE_DIR}
)

target_link_libraries(kms_platform PUBLIC
    kms_core
)

if(WIN32)
    target_link_libraries(kms_platform PRIVATE
        ws2_32
        iphlpapi
        gdi32
        user32
        advapi32
    )
endif()

target_compile_features(kms_platform PUBLIC cxx_std_20)
