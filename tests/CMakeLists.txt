# GoogleTest programs for the C++ SDK.
#
# Each .cpp file in this directory becomes one test executable once it
# exists. The sources arrive with the slice that has cases for them.
# Fetching GoogleTest here keeps the suite ready to register those
# executables without a system copy of the library.

set(QCONTROL_CPP_TEST_SOURCES
    descriptor.cpp
    config.cpp
    session.cpp
    views.cpp
    actions.cpp
    netstat.cpp
    buffer_logger.cpp
)

# GoogleTest is fetched only once a test source exists. Configuring the
# tree before those sources are written does not need network access.
set(QCONTROL_CPP_PRESENT_TESTS "")
foreach(test_source IN LISTS QCONTROL_CPP_TEST_SOURCES)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${test_source}")
        list(APPEND QCONTROL_CPP_PRESENT_TESTS "${test_source}")
    endif()
endforeach()

if(QCONTROL_CPP_PRESENT_TESTS)
    include(FetchContent)
    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    # The SDK tests run under the normal CRT. GoogleTest's own tuple
    # workaround fights some toolchains and is not needed for C++20.
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
    include(GoogleTest)

    foreach(test_source IN LISTS QCONTROL_CPP_PRESENT_TESTS)
        get_filename_component(test_name "${test_source}" NAME_WE)
        add_executable("${test_name}" "${test_source}")
        # The logger flag is one thread_local for every translation unit.
        # This second file is part of the buffer_logger executable so a
        # write from another unit can observe that flag.
        if(test_name STREQUAL "buffer_logger")
            target_sources("${test_name}" PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/logger_other_tu.cpp")
        endif()
        # netstat.cpp shells out to the system C compiler. The paths are
        # forward slashes so a backslash in the C string is not an escape.
        # Example plugins do not receive the fixture.
        if(test_name STREQUAL "netstat")
            file(TO_CMAKE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/c/netstat_events_fixture.c" QCONTROL_NETSTAT_FIXTURE_SOURCE)
            file(TO_CMAKE_PATH "${QCONTROL_CPP_INCLUDE_DIR}" QCONTROL_NETSTAT_INCLUDE_DIR)
            target_compile_definitions("${test_name}" PRIVATE
                "QCONTROL_NETSTAT_FIXTURE_SOURCE=\"${QCONTROL_NETSTAT_FIXTURE_SOURCE}\""
                "QCONTROL_NETSTAT_INCLUDE_DIR=\"${QCONTROL_NETSTAT_INCLUDE_DIR}\"")
        endif()
        target_link_libraries("${test_name}" PRIVATE GTest::gtest_main)
        target_include_directories("${test_name}" PRIVATE "${QCONTROL_CPP_INCLUDE_DIR}")
        target_compile_features("${test_name}" PRIVATE cxx_std_20)
        gtest_discover_tests("${test_name}")
    endforeach()
endif()
