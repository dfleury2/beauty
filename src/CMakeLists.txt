add_library(beauty
    ../include/beauty/acceptor.hpp
    ../include/beauty/application.hpp
    ../include/beauty/attributes.hpp
    ../include/beauty/beauty.hpp
    ../include/beauty/certificate.hpp
    ../include/beauty/client.hpp
    ../include/beauty/connections.hpp
    ../include/beauty/exception.hpp
    ../include/beauty/header.hpp
    ../include/beauty/request.hpp
    ../include/beauty/response.hpp
    ../include/beauty/route.hpp
    ../include/beauty/router.hpp
    ../include/beauty/server.hpp
    ../include/beauty/session.hpp
    ../include/beauty/sha1.hpp
    ../include/beauty/signal.hpp
    ../include/beauty/swagger.hpp
    ../include/beauty/timer.hpp
    ../include/beauty/url.hpp
    ../include/beauty/utils.hpp
    ../include/beauty/websocket_context.hpp
    ../include/beauty/websocket_session.hpp
    ./acceptor.cpp
    ./application.cpp
    ./attributes.cpp
    ./client.cpp
    ./connections.cpp
    ./exception.cpp
    ./route.cpp
    ./router.cpp
    ./server.cpp
    ./session_client.hpp
    ./sha1.cpp
    ./signal.cpp
    ./swagger.cpp
    ./system_authorities.cpp
    ./system_authorities.hpp
    ./timer.cpp
    ./url.cpp
    ./utils.cpp
)

add_library(beauty::beauty ALIAS beauty)

set_target_properties(beauty
    PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib
        ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib
        OUTPUT_NAME beauty
        SOVERSION ${CMAKE_PROJECT_VERSION}
        VERSION ${CMAKE_PROJECT_VERSION}
)

target_compile_features(beauty
    PUBLIC
        cxx_std_17
)

target_compile_options(beauty PRIVATE ${BEAUTY_WARNINGS})

include(GenerateExportHeader)
generate_export_header(beauty EXPORT_FILE_NAME ${CMAKE_BINARY_DIR}/src/beauty/export.hpp)

target_compile_definitions(beauty
	PUBLIC
		"$<$<NOT:$<BOOL:${BUILD_SHARED_LIBS}>>:BEAUTY_STATIC_DEFINE>"
)

if(BEAUTY_ENABLE_OPENSSL)
    target_compile_definitions(beauty
        PUBLIC
            BEAUTY_ENABLE_OPENSSL=1
    )
endif()

if(UNIX)
    target_compile_definitions(beauty
        PRIVATE
            LINUX
            UNIX
    )
    # Only with the optimizations, required by glibc. Some compilers already define it
    target_compile_options(beauty
        PRIVATE
            "$<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:-U_FORTIFY_SOURCE;-D_FORTIFY_SOURCE=2>"
    )
    target_link_options(beauty
        PRIVATE
            # Linux hardening / optimization
            $<$<PLATFORM_ID:Linux>:-Wl,-z,relro>
            $<$<PLATFORM_ID:Linux>:-Wl,--as-needed>
            # macOS equivalents
            $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
            $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip_dylibs>
    )
elseif(WIN32)
    target_compile_definitions(beauty
        PUBLIC
            _WIN32_WINNT=0xA00
            _CRT_SECURE_NO_WARNINGS
            _ITERATOR_DEBUG_LEVEL=$<IF:$<CONFIG:Debug>,2,0>
    )
    target_compile_options(beauty PRIVATE "/bigobj")
endif()

target_include_directories(beauty
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/src>
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(beauty
    PUBLIC
        Boost::boost
        Boost::json
)
if (BEAUTY_ENABLE_OPENSSL)
    target_link_libraries(beauty
        PUBLIC
            OpenSSL::SSL
            ${CMAKE_DL_LIBS}
    )
endif()

if(UNIX)
    target_link_libraries(beauty
        PUBLIC
            Threads::Threads
    )
    if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_link_libraries(beauty
            PUBLIC
                stdc++fs
        )
    endif()
elseif(WIN32)
    target_link_libraries(beauty
        PUBLIC
            CRYPT32.LIB
    )
endif()

configure_file(./version.hpp.in ${CMAKE_BINARY_DIR}/src/beauty/version.hpp)

install(FILES "${CMAKE_BINARY_DIR}/src/beauty/version.hpp" "${CMAKE_BINARY_DIR}/src/beauty/export.hpp"
        DESTINATION include/beauty
)
install(
    DIRECTORY ${PROJECT_SOURCE_DIR}/include/
    DESTINATION include
)

include(GNUInstallDirs)

install(TARGETS beauty
    EXPORT BeautyTargets
    ARCHIVE  DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY  DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME  DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(EXPORT BeautyTargets
    FILE BeautyTargets.cmake
    NAMESPACE beauty::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/beauty
)

# Used by find_package(Beauty), it finds the dependencies before loading the targets
configure_file(./BeautyConfig.cmake.in ${CMAKE_BINARY_DIR}/src/BeautyConfig.cmake @ONLY)
install(FILES "${CMAKE_BINARY_DIR}/src/BeautyConfig.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/beauty
)
