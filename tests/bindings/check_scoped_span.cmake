# Build the same game script twice. A broken restore, reference or query must fail the in-scope control.
file(MAKE_DIRECTORY "${WORK}/project/assets" "${WORK}/offline")
configure_file("${TEMPLATE}" "${WORK}/project/Game.csproj" COPYONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/ScopedSpan.cs" "${WORK}/project/assets/ScopedSpan.cs" COPYONLY)
foreach(mode IN ITEMS CONTROL ESCAPE)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1
            "${CONJURE_DOTNET_EXECUTABLE}" build "${WORK}/project/Game.csproj" --nologo
            --artifacts-path "${WORK}/${mode}" --source "${WORK}/offline" -p:NuGetAudit=false
            "-p:ConjureManagedDir=${SDK}" "-p:DefineConstants=${mode}"
        WORKING_DIRECTORY "${SOURCE_ROOT}"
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
