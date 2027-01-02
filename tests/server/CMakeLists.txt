add_test_executable(
    TEST_NAME server
    SOURCES
        test_acceptor.cpp
        test_body_limit.cpp
        test_connections.cpp
        test_head.cpp
        test_http_conformity.cpp
        test_listen.cpp
        test_long_transaction.cpp
        test_max_connections.cpp
        test_method_not_allowed.cpp
        test_postponed_response.cpp
        test_reset_client.cpp
        test_response_format.cpp
        test_route_exception.cpp
        test_server.cpp
        test_server_lifetime.cpp
        test_server_ssl.cpp
        test_timeout.cpp
        test_websocket_accept.cpp
        test_websocket_error.cpp
        test_websocket_queue_limit.cpp
        test_websocket_session_reset.cpp
        test_websocket_session_strand.cpp
    INCLUDES
        ../include
    LIBRARIES
        beauty::beauty
)

# Certificates used by the HTTPS tests
target_compile_definitions(tst_server PRIVATE
    BEAUTY_TEST_CERTIFICATES_DIR="${PROJECT_SOURCE_DIR}/examples"
)

# timeBeginPeriod, to get the same timer resolution as on Linux
if(WIN32)
    target_link_libraries(tst_server PRIVATE winmm)
endif()

# Separated from the other tests: it may crash
add_test_executable(
    TEST_NAME server_stop
    SOURCES
        test_server_stop.cpp
    LIBRARIES
        beauty::beauty
)
