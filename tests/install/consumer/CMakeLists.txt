cmake_minimum_required(VERSION 3.21)

project(BeautyConsumer LANGUAGES CXX)

# Beauty must find its own dependencies: do not add them here
find_package(Beauty CONFIG REQUIRED)

add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE beauty::beauty)
