set(CLIENT_TEST_SOURCES
    test_big_request_response.cpp
    test_client.cpp
    test_client_disconnected.cpp
    test_client_hosts.cpp
    test_client_queue.cpp
    test_client_swagger.cpp
    test_ws_client.cpp
)

# Test relying on POSIX sockets (poll, getpeername on raw fds): not on Windows
if(NOT WIN32)
    list(APPEND CLIENT_TEST_SOURCES test_ws_client_reset.cpp)
endif()

add_test_executable(
    TEST_NAME
        client
    SOURCES
        ${CLIENT_TEST_SOURCES}
    INCLUDES
        ../include
    LIBRARIES
        beauty::beauty
        Boost::json
)
