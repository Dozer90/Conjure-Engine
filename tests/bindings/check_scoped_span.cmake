# Build the same game script twice. A broken restore, reference or query must fail the in-scope control.
file(MAKE_DIRECTORY "${WORK}/project" "${WORK}/offline")
configure_file("${TEMPLATE}" "${WORK}/project/Game.csproj" COPYONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/ScopedSpan.cs" "${WORK}/project/ScopedSpan.cs" COPYONLY)
foreach(mode IN ITEMS CONTROL ESCAPE)
    execute_process(
        COMMAND "${DOTNET}" build "${WORK}/project/Game.csproj" --nologo --artifacts-path "${WORK}/${mode}"
            --source "${WORK}/offline" -p:NuGetAudit=false "-p:ConjureManagedDir=${SDK}" "-p:DefineConstants=${mode}"
        RESULT_VARIABLE result OUTPUT_VARIABLE log ERROR_VARIABLE log
    )
    if(mode STREQUAL "CONTROL")
        if(NOT result STREQUAL "0")
            message(FATAL_ERROR "The scoped in-query read failed.\n${log}")
        endif()
    elseif(result STREQUAL "0" OR NOT log MATCHES "ScopedSpan[.]cs[(][0-9]+,[0-9]+[)][^\n]*CS8352")
        message(FATAL_ERROR "Returning the scoped query column must fail with CS8352.\n${log}")
    endif()
endforeach()
