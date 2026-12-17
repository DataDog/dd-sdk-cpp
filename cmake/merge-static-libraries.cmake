# Given a static-library target that's installed to destination, adds an install rule
# that replaces the installed library with one that also contains every member of the
# static libraries listed after destination. Consumers of the installed library then
# link a single archive, without needing to know about the libraries merged into it.
#
# As with debug-info.cmake, this is deliberately done at install time only: the library
# in the build tree is left exactly as the build produced it, so that targets in the
# same build that also link the merged libraries don't see duplicate definitions.
#
# The merged library is written from the library in the build tree (rather than the
# installed copy), so re-running the install produces the same result.
function(install_merged_static_library target_name destination)
    set(libraries ${ARGN})
    if(NOT libraries)
        return()
    endif()

    if(APPLE)
        # Apple's libtool merges archives directly, including universal archives, which
        # it merges one architecture at a time. Don't pick up GNU libtool, which
        # Homebrew installs as glibtool.
        find_program(DD_APPLE_LIBTOOL_EXECUTABLE libtool
            PATHS /usr/bin NO_DEFAULT_PATH REQUIRED
        )
        set(install_code [[
            set(library "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/@destination@/@library_file_name@")
            message(STATUS "Merging into ${library}: @libraries@")
            execute_process(
                COMMAND "@DD_APPLE_LIBTOOL_EXECUTABLE@" -static -no_warning_for_no_symbols
                        -o "${library}" "@library_file@" @libraries_quoted@
                COMMAND_ERROR_IS_FATAL ANY
            )
        ]])
    elseif(MSVC)
        # lib.exe (or llvm-lib, for clang-cl) accepts other libraries as inputs and
        # copies their members into the output library
        set(install_code [[
            set(library "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/@destination@/@library_file_name@")
            message(STATUS "Merging into ${library}: @libraries@")
            execute_process(
                COMMAND "@CMAKE_AR@" /NOLOGO "/OUT:${library}" "@library_file@" @libraries_quoted@
                COMMAND_ERROR_IS_FATAL ANY
            )
        ]])
    else()
        # GNU ar and llvm-ar can only copy the members of one archive into another via
        # an MRI script (ADDLIB). MRI scripts can't quote paths, and treat some
        # characters (such as '+', as in 'libstdc++') specially, so each library is
        # first copied to a scratch directory under a plain name.
        set(install_code [[
            set(library "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/@destination@/@library_file_name@")
            message(STATUS "Merging into ${library}: @libraries@")
            set(scratch_dir "@CMAKE_CURRENT_BINARY_DIR@/merge-static-libraries")
            file(REMOVE_RECURSE "${scratch_dir}")
            file(MAKE_DIRECTORY "${scratch_dir}")
            set(inputs "@library_file@" @libraries_quoted@)
            set(script "CREATE merged.a\n")
            set(index 0)
            foreach(input IN LISTS inputs)
                file(COPY_FILE "${input}" "${scratch_dir}/input${index}.a")
                string(APPEND script "ADDLIB input${index}.a\n")
                math(EXPR index "${index} + 1")
            endforeach()
            string(APPEND script "SAVE\nEND\n")
            file(WRITE "${scratch_dir}/merge.mri" "${script}")
            execute_process(
                COMMAND "@CMAKE_AR@" -M
                INPUT_FILE "${scratch_dir}/merge.mri"
                WORKING_DIRECTORY "${scratch_dir}"
                COMMAND_ERROR_IS_FATAL ANY
            )
            file(COPY_FILE "${scratch_dir}/merged.a" "${library}")
            file(REMOVE_RECURSE "${scratch_dir}")
        ]])
    endif()

    # Substitute configure-time values (@VAR@) into the install script, leaving ${VAR}
    # references to be resolved at install time; generator expressions in the resulting
    # code are evaluated by install(CODE)
    set(library_file "$<TARGET_FILE:${target_name}>")
    set(library_file_name "$<TARGET_FILE_NAME:${target_name}>")
    set(libraries_quoted "")
    foreach(library IN LISTS libraries)
        string(APPEND libraries_quoted " \"${library}\"")
    endforeach()
    list(JOIN libraries " " libraries)
    string(CONFIGURE "${install_code}" install_code @ONLY)
    install(CODE "${install_code}")
endfunction()
