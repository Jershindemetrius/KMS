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
    interface/ICredentialStore.hpp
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
        windows/WindowsCredentialStore.hpp
        windows/WindowsCredentialStore.cpp
    )
elseif(APPLE)
    enable_language(OBJCXX)
    list(APPEND PLATFORM_SOURCES
        macos/MacOSPlatformFactory.cpp
        macos/MacOSPlatformImplementations.hpp
        macos/MacOSPlatformImplementations.mm
        macos/MacOSCredentialStore.hpp
        macos/MacOSCredentialStore.mm
    )
elseif(UNIX)
    list(APPEND PLATFORM_SOURCES
        linux/LinuxPlatformFactory.cpp
        linux/LinuxPlatformImplementations.hpp
        linux/LinuxPlatformImplementations.cpp
        linux/LinuxWaylandScreenCapture.hpp
        linux/LinuxWaylandScreenCapture.cpp
        linux/LinuxCredentialStore.hpp
        linux/LinuxCredentialStore.cpp
    )
else()
    list(APPEND PLATFORM_SOURCES
        interface/PlatformFactoryFallback.cpp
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
        crypt32
    )

elseif(APPLE)
    find_library(CORE_GRAPHICS_FRAMEWORK CoreGraphics REQUIRED)
    find_library(APPLICATION_SERVICES_FRAMEWORK ApplicationServices REQUIRED)
    find_library(APPKIT_FRAMEWORK AppKit REQUIRED)
    find_library(IOKIT_FRAMEWORK IOKit REQUIRED)
    find_library(SCREEN_CAPTURE_KIT_FRAMEWORK ScreenCaptureKit REQUIRED)
    find_library(CORE_MEDIA_FRAMEWORK CoreMedia REQUIRED)
    find_library(CORE_VIDEO_FRAMEWORK CoreVideo REQUIRED)
    find_library(SECURITY_FRAMEWORK Security REQUIRED)
    target_link_libraries(kms_platform PUBLIC
        ${CORE_GRAPHICS_FRAMEWORK}
        ${APPLICATION_SERVICES_FRAMEWORK}
        ${APPKIT_FRAMEWORK}
        ${IOKIT_FRAMEWORK}
        ${SCREEN_CAPTURE_KIT_FRAMEWORK}
        ${CORE_MEDIA_FRAMEWORK}
        ${CORE_VIDEO_FRAMEWORK}
        ${SECURITY_FRAMEWORK}
    )
elseif(UNIX)
    find_package(X11)
    if(X11_FOUND)
        target_compile_definitions(kms_platform PUBLIC HAVE_X11=1)
        target_link_libraries(kms_platform PUBLIC ${X11_LIBRARIES})
        if(X11_XTest_FOUND)
            target_compile_definitions(kms_platform PUBLIC HAVE_X11_XTEST=1)
            target_link_libraries(kms_platform PUBLIC ${X11_XTest_LIB})
            if(DEFINED X11_XTest_INCLUDE_PATH AND X11_XTest_INCLUDE_PATH)
                target_include_directories(kms_platform PUBLIC ${X11_XTest_INCLUDE_PATH})
            endif()
        endif()
        target_include_directories(kms_platform PUBLIC ${X11_INCLUDE_DIR})
    endif()

    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(PIPEWIRE libpipewire-0.3)
        if(PIPEWIRE_FOUND)
            target_compile_definitions(kms_platform PUBLIC HAVE_WAYLAND_PIPEWIRE=1)
            target_include_directories(kms_platform PUBLIC ${PIPEWIRE_INCLUDE_DIRS})
            target_link_libraries(kms_platform PUBLIC ${PIPEWIRE_LIBRARIES})
        endif()
    endif()
endif()

target_compile_features(kms_platform PUBLIC cxx_std_20)
