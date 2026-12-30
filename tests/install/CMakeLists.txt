# Install Beauty, then build another project using it with find_package()
set(INSTALL_PREFIX ${CMAKE_CURRENT_BINARY_DIR}/prefix)

add_test(
    NAME install
    COMMAND ${CMAKE_COMMAND}
        --install ${PROJECT_BINARY_DIR}
        --config $<CONFIG>
        --prefix ${INSTALL_PREFIX}
)

add_test(
    NAME find_package
    COMMAND ${CMAKE_CTEST_COMMAND}
        --build-and-test
            ${CMAKE_CURRENT_SOURCE_DIR}/consumer
            ${CMAKE_CURRENT_BINARY_DIR}/consumer
        --build-generator ${CMAKE_GENERATOR}
        --build-config $<CONFIG>
        --build-options
            -DCMAKE_BUILD_TYPE=$<CONFIG>
            -DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}
            -DBoost_DIR=${Boost_DIR}
            -DBeauty_DIR=${INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}/cmake/beauty
)

set_tests_properties(install PROPERTIES FIXTURES_SETUP beauty_installed)
set_tests_properties(find_package PROPERTIES FIXTURES_REQUIRED beauty_installed)
