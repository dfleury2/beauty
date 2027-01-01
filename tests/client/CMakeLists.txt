set(CLIENT_TEST_SOURCES
    test_big_request_response.cpp
    test_client.cpp
    test_client_authorization.cpp
    test_client_disconnected.cpp
    test_client_head.cpp
    test_client_hosts.cpp
    test_client_idle.cpp
    test_client_queue.cpp
    test_client_scheme.cpp
    test_client_ssl.cpp
    test_client_swagger.cpp
    test_ws_client.cpp
    test_ws_client_reconnection.cpp
)

# Tests relying on POSIX sockets (poll, getpeername on raw fds), or replacing getaddrinfo():
# not on Windows
if(NOT WIN32)
    list(APPEND CLIENT_TEST_SOURCES
        test_client_timeout.cpp
        test_ws_client_reset.cpp
    )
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
        ${CMAKE_DL_LIBS}
)

# Certificates used by the HTTPS tests
target_compile_definitions(tst_client PRIVATE
    BEAUTY_CLIENT_TEST_CERTIFICATES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/certificates"
)
