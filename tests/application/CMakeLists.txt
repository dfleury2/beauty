add_test_executable(
    TEST_NAME
        application
    SOURCES
        test_application.cpp
    LIBRARIES
        beauty::beauty
)

add_test_executable(
    TEST_NAME
        application_exit
    SOURCES
        test_application_exit.cpp
    LIBRARIES
        beauty::beauty
)
set_tests_properties(application_exit.t PROPERTIES TIMEOUT 10)
