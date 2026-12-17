# Builds an executable against a packaged build of dd-sdk-cpp the way that we document
# for consumers: find_package(Datadog), then datadog_enable(). The build fails if the
# package's CMake config can't resolve the SDK's link dependencies.
# tools/check-package/main.py configures this project with the same toolchain file as
# the package build, then verifies the build output (e.g. that datadog_enable() deployed
# crashpad_handler alongside the executable) and runs the executable.
cmake_minimum_required(VERSION 3.21)
project(dd_sdk_cpp_consumer_test CXX)

# Datadog_DIR must point to the package's lib/cmake/Datadog directory
find_package(Datadog REQUIRED CONFIG)

add_executable(consumer_test consumer_test.cpp)
datadog_enable(consumer_test)
