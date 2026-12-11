add_test_executable(
    TEST_NAME timer
    SOURCES
        test_after.cpp
        test_repeat.cpp
        test_timer.cpp
    INCLUDES
        ../include
    LIBRARIES
        beauty::beauty
)

# timeBeginPeriod, to get the same timer resolution as on Linux
if(WIN32)
    target_link_libraries(tst_timer PRIVATE winmm)
endif()
