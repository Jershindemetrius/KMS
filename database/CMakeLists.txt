cmake_minimum_required(VERSION 3.20)

add_library(kms_database STATIC
    src/DatabaseManager.hpp
    src/DatabaseManager.cpp
    src/PostgresClient.hpp
    src/PostgresClient.cpp
    src/Repositories/UserRepository.hpp
    src/Repositories/DeviceRepository.hpp
    src/Repositories/SessionRepository.hpp
    src/Repositories/AuditRepository.hpp
)

target_include_directories(kms_database PUBLIC
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(kms_database PUBLIC
    kms_core
    kms_platform
)

if(PostgreSQL_FOUND)
    target_include_directories(kms_database PUBLIC ${PostgreSQL_INCLUDE_DIRS} ${PostgreSQL_INCLUDE_DIR})
    target_link_libraries(kms_database PUBLIC ${PostgreSQL_LIBRARIES} ${PostgreSQL_LIBRARY})
endif()

target_compile_features(kms_database PUBLIC cxx_std_20)

