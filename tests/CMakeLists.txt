
FetchContent_Declare(
    googletest
    URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

include(GoogleTest)

# Every tests/*_test.cpp file is picked up automatically
file(GLOB MUTEXP_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*_test.cpp)

add_executable(mutexp_tests ${MUTEXP_TEST_SOURCES})
target_link_libraries(mutexp_tests PRIVATE mutexp mutexp_warnings GTest::gtest_main GTest::gmock)

# List tests when ctest runs, not at build time (so `setarch -R ctest` covers TSan too)
gtest_discover_tests(mutexp_tests DISCOVERY_MODE PRE_TEST)
