# One numeric version for the launcher, the native client and the separate
# Win32 build. A change to the top-level project reconfigures both trees.
set(_root "${CMAKE_CURRENT_LIST_DIR}/../CMakeLists.txt")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_root}")
file(STRINGS "${_root}" _version_line REGEX "^project\\(TDURecompilation VERSION ")
if(NOT _version_line MATCHES "VERSION ([0-9]+)\\.([0-9]+)\\.([0-9]+) ")
    message(FATAL_ERROR "Missing Project Oahu package version")
endif()
set(oahu_version "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}")
set(oahu_numbers "${CMAKE_MATCH_1},${CMAKE_MATCH_2},${CMAKE_MATCH_3},0")

function(oahu_identity target filename description)
    if(filename MATCHES "\\.dll$")
        set(file_kind 2)
    else()
        set(file_kind 1)
    endif()
    set(resource "${CMAKE_CURRENT_BINARY_DIR}/${target}_identity.rc")
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/program_identity.rc.in"
        "${resource}" @ONLY)
    target_sources(${target} PRIVATE "${resource}")
    if(BUILD_TESTING OR PROJECT_NAME STREQUAL "TDURecompilationObservationMod")
        if(NOT Python3_EXECUTABLE)
            find_package(Python3 REQUIRED COMPONENTS Interpreter)
        endif()
        add_test(NAME identity_${target}
            COMMAND "${Python3_EXECUTABLE}" -I -B
                "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/release/program_identity.py"
                "${oahu_version}" "$<TARGET_FILE:${target}>" "${filename}")
    endif()
endfunction()
