include(FetchContent)

# Disable Catch2 docs, tests, and examples
set(CATCH_INSTALL_DOCS OFF)
set(CATCH_INSTALL_HELPERS OFF)
set(CATCH_BUILD_TESTING OFF)
set(CATCH_BUILD_EXAMPLES OFF)
set(CATCH_BUILD_EXTRA_TESTS OFF)
set(CATCH_BUILD_FUZZERS OFF)

FetchContent_Declare(
    Catch2
    URL "https://github.com/catchorg/Catch2/archive/refs/tags/v3.9.0.tar.gz"
    URL_MD5 "e06399e3f661b72080a0eabe9643b461"
)
FetchContent_MakeAvailable(Catch2)

# When _UNICODE is defined (as in CI's Windows UNICODE builds), Catch2WithMain defines
# wmain() instead of main(), which fails to link into our console test executable.
# Always use main().
target_compile_definitions(Catch2WithMain PRIVATE DO_NOT_USE_WMAIN)
