cmake_minimum_required(VERSION 3.20)
project(remoteplay VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT WIN32)
  message(FATAL_ERROR "remoteplay so roda no Windows.")
endif()

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# ---------------------------------------------------------------- mbedTLS ---
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MBEDTLS_LIBRARY ON CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
set(GEN_FILES OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/mbedtls EXCLUDE_FROM_ALL)

# --------------------------------------------------------------- mongoose ---
add_library(mongoose STATIC third_party/mongoose/mongoose.c)
target_include_directories(mongoose PUBLIC third_party/mongoose)
target_compile_definitions(mongoose PUBLIC MG_TLS=MG_TLS_MBED MG_ENABLE_LINES=0)
target_link_libraries(mongoose PUBLIC mbedtls mbedx509 mbedcrypto ws2_32)

# ------------------------------------------------- web assets (embutidos) ---
file(GLOB_RECURSE WEB_FILES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/web/*)
set(WEB_ASSETS_C ${CMAKE_BINARY_DIR}/generated/web_assets.c)
add_custom_command(
  OUTPUT ${WEB_ASSETS_C}
  COMMAND ${CMAKE_COMMAND} -DWEB_DIR=${CMAKE_SOURCE_DIR}/web -DOUT=${WEB_ASSETS_C}
          -P ${CMAKE_SOURCE_DIR}/tools/embed_web.cmake
  DEPENDS ${WEB_FILES} ${CMAKE_SOURCE_DIR}/tools/embed_web.cmake
  COMMENT "Embutindo arquivos web"
  VERBATIM)

# ------------------------------------------------------------- remoteplay ---
add_executable(remoteplay
  src/main.c
  src/core/log.c
  src/core/fsutil.c
  src/net/netinfo.c
  src/net/cert.c
  src/net/server.c
  ${WEB_ASSETS_C})

target_include_directories(remoteplay PRIVATE src)
target_compile_definitions(remoteplay PRIVATE
  WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 UNICODE _UNICODE
  RP_VERSION="${PROJECT_VERSION}")
target_link_libraries(remoteplay PRIVATE mongoose mbedtls mbedx509 mbedcrypto
  ws2_32 iphlpapi bcrypt advapi32 winmm)

if(MSVC)
  set_property(TARGET remoteplay mongoose PROPERTY
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_compile_options(remoteplay PRIVATE /W4 /utf-8)
else()
  target_compile_options(remoteplay PRIVATE -Wall -Wextra -Wno-unused-parameter)
  # exe unico: sem DLLs do MinGW (libgcc / winpthread)
  target_link_options(remoteplay PRIVATE -static -municode)
endif()
