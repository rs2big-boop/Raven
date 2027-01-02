cmake_minimum_required(VERSION 3.20)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/RavenNativeCryptoDependencies.cmake")

# Simulate FindOpenSSL static pkg-config metadata; duplicate prerequisites
# intentionally retained to avoid changing static library resolution order.
set(OPENSSL_CRYPTO_LIBRARY "/opt/test/libcrypto.a")
set(CMAKE_DL_LIBS dl)
set(OPENSSL_CRYPTO_LIBRARIES
    "${OPENSSL_CRYPTO_LIBRARY}" "OpenSSL::Crypto" "z" ":libjitterentropy.so.3"
    "zstd" ":libjitterentropy.so.3" "-Wl,--as-needed"
    "/opt/path with spaces/libz.a" "dl"
    ":../outside.so" "::libbad.so" ":lib with spaces.so" "lib$bad" "unknown::target"
    "abc.def+ghi-jkl_mno")
raven_native_crypto_dependencies(actual)
set(expected [=[    "-lz",
    "-l:libjitterentropy.so.3",
    "-lzstd",
    "-l:libjitterentropy.so.3",
    "-Wl,--as-needed",
    "/opt/path with spaces/libz.a",
    "-labc.def+ghi-jkl_mno",
]=])
# Absolute path syntax is host-specific; test suite also runs on Windows,
# where the POSIX path above is only a synthetic input.
if(NOT IS_ABSOLUTE "/opt/path with spaces/libz.a")
    string(REPLACE "    \"/opt/path with spaces/libz.a\",\n" "" expected "${expected}")
endif()
if(NOT actual STREQUAL expected)
    message(FATAL_ERROR "Unexpected ordered native dependencies:\nactual=[${actual}]\nexpected=[${expected}]")
endif()

set(OPENSSL_CRYPTO_LIBRARIES "${OPENSSL_CRYPTO_LIBRARY}" "OpenSSL::Crypto" "dl")
raven_native_crypto_dependencies(actual)
if(NOT actual STREQUAL "")
    message(FATAL_ERROR "Expected no additional dependencies, got: ${actual}")
endif()

# Distinguish exact-filename metadata from malformed colon-prefixed names,
# while preserving actual host absolute paths, driver flags and C++ escaping.
set(OPENSSL_CRYPTO_LIBRARIES
    ":libfoo.so.12" "::libbad.so" ":" ":../outside.so" ":lib with spaces.so"
    "-l:libfoo.so.12"
    [=[C:/Program Files/vendor/libz.lib]=]
    [=[C:\Program Files\vendor\libz.lib]=]
    [=[\\server\share\libz.lib]=]
    [=[//server/share/libz.lib]=]
    "unknown::target" "z" "z")
raven_native_crypto_dependencies(actual)
set(expected [=[    "-l:libfoo.so.12",
    "-l:libfoo.so.12",
]=])
# Drive and backslash UNC paths are Windows path syntax. Both must survive
# as one argument with C++ backslashes escaped; POSIX treats them as relative.
if(CMAKE_HOST_WIN32)
    string(APPEND expected [=[    "C:/Program Files/vendor/libz.lib",
    "C:\\Program Files\\vendor\\libz.lib",
    "\\\\server\\share\\libz.lib",
]=])
endif()
string(APPEND expected [=[    "//server/share/libz.lib",
    "-lz",
    "-lz",
]=])
if(NOT actual STREQUAL expected)
    message(FATAL_ERROR "Unexpected path/filename native dependencies:\nactual=[${actual}]\nexpected=[${expected}]")
endif()
