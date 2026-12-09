include(FetchContent)

set(URIPARSER_SHARED_LIBS OFF)
set(URIPARSER_BUILD_CHAR ON)
set(URIPARSER_BUILD_WCHAR_T OFF)
set(URIPARSER_BUILD_DOCS OFF)
set(URIPARSER_BUILD_TESTS OFF)
set(URIPARSER_BUILD_FUZZERS OFF)
set(URIPARSER_OSSFUZZ_BUILD OFF)
set(URIPARSER_BUILD_TOOLS OFF)
set(URIPARSER_ENABLE_INSTALL OFF)

set(_original_fetchcontent_try_find_package_mode ${FETCHCONTENT_TRY_FIND_PACKAGE_MODE})
set(FETCHCONTENT_TRY_FIND_PACKAGE_MODE NEVER)
FetchContent_Declare(
    uriparser
    URL "https://github.com/uriparser/uriparser/releases/download/uriparser-1.0.3/uriparser-1.0.3.tar.gz"
    URL_HASH "SHA256=b5014a630e61e085787f760c83675a35ef8e719972b05e8f61ff2f48692b15dc"
)
set(FETCHCONTENT_TRY_FIND_PACKAGE_MODE ${_original_fetchcontent_try_find_package_mode})
FetchContent_MakeAvailable(uriparser)

get_target_property(uriparser_definitions uriparser COMPILE_DEFINITIONS)
list(REMOVE_ITEM uriparser_definitions URI_VISIBILITY)
set_property(TARGET uriparser PROPERTY COMPILE_DEFINITIONS ${uriparser_definitions})
target_include_directories(uriparser SYSTEM INTERFACE
    $<BUILD_INTERFACE:${uriparser_SOURCE_DIR}/include>
)
set_target_properties(uriparser PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
    C_CLANG_TIDY ""
)
target_enable_parallel_compilation(uriparser)
target_enable_sanitizers(uriparser)
if(MSVC)
    target_compile_options(uriparser PRIVATE /utf-8)
    if(DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
        set_property(TARGET uriparser PROPERTY MSVC_RUNTIME_LIBRARY "${CMAKE_MSVC_RUNTIME_LIBRARY}")
    endif()
endif()

if(DD_BUILD_INSTALL)
    install(TARGETS uriparser
        EXPORT DatadogTargets
        ARCHIVE DESTINATION lib
        PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/uriparser EXCLUDE_FROM_ALL
    )
endif()
