cmake_minimum_required(VERSION 3.21)

project(BeautyTestPackage LANGUAGES CXX)

# Beauty must bring its own dependencies: do not add them here
find_package(Beauty CONFIG REQUIRED)

add_executable(test_package main.cpp)
target_link_libraries(test_package PRIVATE beauty::beauty)
target_compile_features(test_package PRIVATE cxx_std_17)
