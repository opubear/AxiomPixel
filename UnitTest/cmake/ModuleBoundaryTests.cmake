if(NOT DEFINED FIXTURE_ROOT)
    message(FATAL_ERROR "FIXTURE_ROOT is required")
endif()

function(check_boundary name owner dependency include_text diagnostic)
    set(root "${FIXTURE_ROOT}/${name}")
    file(MAKE_DIRECTORY "${root}/Dev/Debug" "${root}/Runtime/Gameplay"
        "${root}/Runtime/Simulation" "${root}/Runtime/Render" "${root}/Runtime/System")
    get_filename_component(owner_directory "${root}/${owner}" DIRECTORY)
    get_filename_component(dependency_directory "${root}/${dependency}" DIRECTORY)
    file(MAKE_DIRECTORY "${owner_directory}" "${dependency_directory}")
    file(WRITE "${root}/${dependency}" "#pragma once\n")
    file(WRITE "${root}/${owner}" "${include_text}\n")
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DPIXEL_SOURCE_DIR=${root}"
        -P "${CMAKE_CURRENT_LIST_DIR}/VerifyModuleBoundaries.cmake"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(diagnostic STREQUAL "")
        if(NOT result STREQUAL "0")
            message(FATAL_ERROR "${name}: permitted dependency rejected: ${output}${error}")
        endif()
    else()
        string(FIND "${error}" "${owner}" source_position)
        string(FIND "${error}" "${dependency}" dependency_position)
        if(result STREQUAL "0" OR NOT error MATCHES "${diagnostic}"
            OR source_position EQUAL -1 OR dependency_position EQUAL -1)
            message(FATAL_ERROR "${name}: expected ${diagnostic} for ${owner} -> ${dependency}, got ${result}: ${output}${error}")
        endif()
    endif()
endfunction()

foreach(style IN ITEMS quoted angle)
    if(style STREQUAL "quoted")
        set(open "\"")
        set(close "\"")
    else()
        set(open "<")
        set(close ">")
    endif()
    foreach(extension IN ITEMS h hpp hxx inl c cc cpp cxx)
        check_boundary("${style}_${extension}" "Runtime/Gameplay/Canary.${extension}" "Runtime/Render/Canary.h"
            "# include${open}Runtime/Render/Canary.h${close}" "Gameplay depends on a runtime consumer")
    endforeach()
    check_boundary("${style}_gameplay_simulation" "Runtime/Gameplay/Canary.cpp" "Runtime/Simulation/Canary.h"
        "#include ${open}Runtime/Simulation/Canary.h${close}" "")
    check_boundary("${style}_application" "Runtime/Gameplay/Application/Canary.cpp" "Runtime/Render/Canary.h"
        "#include ${open}Runtime/Render/Canary.h${close}" "")
    check_boundary("${style}_simulation_gameplay" "Runtime/Simulation/Canary.cpp" "Runtime/Gameplay/Canary.h"
        "#include ${open}Runtime/Gameplay/Canary.h${close}" "Simulation depends on an active consumer")
    check_boundary("${style}_input_gameplay" "Runtime/System/IO/Input/Canary.cpp" "Runtime/Gameplay/Canary.h"
        "#include ${open}Runtime/Gameplay/Canary.h${close}" "")
    check_boundary("${style}_input_render" "Runtime/System/IO/Input/Canary.cpp" "Runtime/Render/Canary.h"
        "#include ${open}Runtime/Render/Canary.h${close}" "Input bypasses gameplay or presentation ports")
    check_boundary("${style}_system_input" "Runtime/System/Service/Canary.cpp" "Runtime/System/IO/Input/Canary.h"
        "#include ${open}Runtime/System/IO/Input/Canary.h${close}" "System depends on its client")
    check_boundary("${style}_normalized" "Runtime/Gameplay/Canary.cpp" "Runtime/Render/Canary.h"
        "#include ${open}Runtime/Gameplay/../Render/Canary.h${close}" "Gameplay depends on a runtime consumer")
endforeach()
check_boundary(relative "Runtime/Gameplay/Canary.cpp" "Runtime/Render/Canary.h"
    "#include \"../Render/Canary.h\"" "Gameplay depends on a runtime consumer")
foreach(owner IN ITEMS Runtime/Gameplay/Actors Runtime/Render)
    string(REPLACE "/" "_" fixture "${owner}")
    check_boundary("${fixture}_dev" "${owner}/Canary.cpp" "Dev/Debug/UI/Canary.h"
        "#include <Dev/Debug/UI/Canary.h>" "Runtime depends on dev implementation")
    file(RELATIVE_PATH header "/${owner}" "/Dev/Debug/UI/Canary.h")
    check_boundary("${fixture}_relative_dev" "${owner}/Canary.cpp" "Dev/Debug/UI/Canary.h"
        "#include \"${header}\"" "Runtime depends on dev implementation")
    check_boundary("${fixture}_profiler" "${owner}/Canary.cpp" "Dev/Debug/Performance/FrameProfiler.h"
        "#include <Dev/Debug/Performance/FrameProfiler.h>" "")
endforeach()
check_boundary(application_debug_ui "Runtime/Gameplay/Application/PixelGame.h" "Dev/Debug/UI/PixelDebugUI.h"
    "#include <Dev/Debug/UI/PixelDebugUI.h>" "")
check_boundary(application_unrelated_dev "Runtime/Gameplay/Application/PixelGame.h" "Dev/Debug/Formula/Canary.h"
    "#include <Dev/Debug/Formula/Canary.h>" "Runtime depends on dev implementation")
check_boundary(garden "Runtime/Render/Canary.cpp" "Runtime/Gameplay/Garden/ForceGarden.h"
    "#include <Runtime/Gameplay/Garden/ForceGarden.h>" "")
message(STATUS "Module boundary positive/negative fixtures passed")
