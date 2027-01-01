cmake_minimum_required(VERSION 3.21)

set(VERSION 1.0.8)

project(Beauty LANGUAGES CXX VERSION ${VERSION})

option(BEAUTY_ENABLE_OPENSSL "Enable OpenSSL support" OFF)
option(BEAUTY_BUILD_EXAMPLES "Build examples" ON)
option(BUILD_TESTING "Build tests" ON)

find_package(Boost CONFIG COMPONENTS json REQUIRED)
if (BEAUTY_ENABLE_OPENSSL)
    # Without CONFIG: the OpenSSL of the system often has no CMake configuration file
    find_package(OpenSSL REQUIRED)
endif()

if(UNIX)
    set(THREADS_PREFER_PTHREAD_FLAG ON)
    find_package(Threads REQUIRED)
endif()

# Warnings of the Beauty code only: the projects using it keep their own options.
# The callbacks often ignore one of their parameters, this is not reported.
# Nor are the standard types in the exported classes (C4251, C4275).
if(MSVC)
    set(BEAUTY_WARNINGS /W4 /wd4100 /wd4251 /wd4275)
else()
    set(BEAUTY_WARNINGS -Wall -Wextra -Wno-unused-parameter)
endif()

# In C++17, MSVC wrongly requires to capture the local constants used in a lambda (C3493)
if(MSVC)
    add_compile_options(/Zc:lambda)
endif()

# Beauty
add_subdirectory(src)

if (BEAUTY_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if (BUILD_TESTING)
  include(CTest)
  enable_testing()
  add_subdirectory(tests)
endif()
