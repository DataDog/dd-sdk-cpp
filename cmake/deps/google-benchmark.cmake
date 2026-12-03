include(FetchContent)

# Build only the Google Benchmark library: skip its own tests, install rules, and docs.
# BENCHMARK_ENABLE_WERROR is disabled so that warnings from newer compilers in the
# library's own sources don't fail our build.
set(BENCHMARK_ENABLE_TESTING OFF)
set(BENCHMARK_ENABLE_GTEST_TESTS OFF)
set(BENCHMARK_ENABLE_INSTALL OFF)
set(BENCHMARK_INSTALL_DOCS OFF)
set(BENCHMARK_ENABLE_WERROR OFF)

FetchContent_Declare(
    googlebenchmark
    URL "https://github.com/google/benchmark/archive/refs/tags/v1.10.0.tar.gz"
    URL_MD5 "046d7d6b9a11db09693af9ea2a8c7a82"
)
FetchContent_MakeAvailable(googlebenchmark)
