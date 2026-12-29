# Functions that add install rules to ensure that a separate debug-info file (.pdb on
# Windows; .dSYM on macOS; .debug on Linux) will be installed alongside a binary.
#
# In configurations that don't include debug info (e.g. Release and MinSizeRel), these
# rules do nothing. In Debug and RelWithDebInfo, `cmake --install` (or building the
# `package` target) will copy the linker-generated PDB on Windows, run dsymutil to
# generate a .dSYM on macOS, and run objcopy on Linux to split debug info out of the
# installed binary.
#
# This work is deliberately done at install time only: it primarily serves to shape the
# artifacts that we distribute in our release process. In development builds of the SDK,
# and in projects that consume the SDK via FetchContent (where DD_BUILD_INSTALL is off
# by default), binaries in the build tree are left exactly as the build produced them.

# Given a shared-library target, installs debug info for the library (.dll, .dylib, or
# .so): on Windows, the PDB is installed to runtime_destination, alongside the DLL;
# elsewhere, debug info is installed to library_destination.
function(install_shared_library_debug_info target_name library_destination runtime_destination)
    if(MSVC)
        set(destination ${runtime_destination})
    else()
        set(destination ${library_destination})
    endif()
    _install_debug_info(
        "$<TARGET_FILE:${target_name}>"
        "$<TARGET_FILE_NAME:${target_name}>"
        "$<TARGET_PDB_FILE:${target_name}>"
        ${destination}
    )
endfunction()

# Given the path to an executable (or other binary) in the build tree that's installed
# to destination via install(PROGRAMS), along with the path to the PDB that the linker
# wrote for it on Windows, installs debug info for that binary to destination.
function(install_binary_debug_info binary_file pdb_file destination)
    get_filename_component(binary_file_name "${binary_file}" NAME)
    _install_debug_info("${binary_file}" "${binary_file_name}" "${pdb_file}" ${destination})
endfunction()

# Internal: installs debug info for the binary at binary_file (which may contain
# generator expressions), installed as destination/binary_file_name. pdb_file is only
# used on Windows.
function(_install_debug_info binary_file binary_file_name pdb_file destination)
    if(MSVC)
        # When linking with /DEBUG (as CMake does for Debug and RelWithDebInfo), the
        # linker writes a self-contained PDB for the binary; OPTIONAL skips this rule for
        # configurations that don't produce one
        install(FILES "${pdb_file}"
            DESTINATION ${destination}
            OPTIONAL
        )
        return()
    elseif(APPLE)
        # On macOS, the linker doesn't copy DWARF into the binary: it records a "debug
        # map" of paths to the object files that contain it, which are only valid on the
        # build machine. dsymutil follows that map to produce a standalone .dSYM bundle,
        # which tools match to the binary by UUID (one per architecture, for universal
        # builds).
        find_program(DD_DSYMUTIL_EXECUTABLE dsymutil REQUIRED)
        set(install_code [[
            if($<CONFIG:Debug,RelWithDebInfo>)
                set(dsym "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/@destination@/@binary_file_name@.dSYM")
                message(STATUS "Installing: ${dsym}")
                file(REMOVE_RECURSE "${dsym}")
                execute_process(
                    COMMAND "@DD_DSYMUTIL_EXECUTABLE@" "@binary_file@" -o "${dsym}"
                    COMMAND_ERROR_IS_FATAL ANY
                )
            endif()
        ]])
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Copy debug sections from the binary in the build tree (which always has them)
        # to a .debug file, then strip debug sections from the installed binary and point
        # its .gnu_debuglink at that file. The debug link is removed and re-added in two
        # steps so that re-running the install (when the installed binary is already up
        # to date, and therefore already stripped) is harmless.
        set(install_code [[
            if($<CONFIG:Debug,RelWithDebInfo>)
                set(objcopy "@CMAKE_OBJCOPY@")
                if(NOT objcopy)
                    message(FATAL_ERROR "objcopy is required to split debug info from @binary_file_name@")
                endif()
                set(binary "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/@destination@/@binary_file_name@")
                message(STATUS "Installing: ${binary}.debug")
                execute_process(
                    COMMAND "${objcopy}" --only-keep-debug "@binary_file@" "${binary}.debug"
                    COMMAND_ERROR_IS_FATAL ANY
                )
                execute_process(
                    COMMAND "${objcopy}" --strip-debug --remove-section=.gnu_debuglink "${binary}"
                    COMMAND_ERROR_IS_FATAL ANY
                )
                execute_process(
                    COMMAND "${objcopy}" "--add-gnu-debuglink=${binary}.debug" "${binary}"
                    COMMAND_ERROR_IS_FATAL ANY
                )
            endif()
        ]])
    else()
        return()
    endif()

    # Substitute configure-time values (@VAR@) into the install script, leaving ${VAR}
    # references to be resolved at install time; generator expressions in the resulting
    # code are evaluated by install(CODE)
    string(CONFIGURE "${install_code}" install_code @ONLY)
    install(CODE "${install_code}")
endfunction()
