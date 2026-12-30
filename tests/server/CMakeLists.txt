add_test_executable(
    TEST_NAME server
    SOURCES
        test_long_transaction.cpp
        test_postponed_response.cpp
        test_reset_client.cpp
        test_server.cpp
        test_websocket_session_reset.cpp
    INCLUDES
        ../include
    LIBRARIES
        beauty::beauty
)

# timeBeginPeriod, to get the same timer resolution as on Linux
if(WIN32)
    target_link_libraries(tst_server PRIVATE winmm)
endif()
