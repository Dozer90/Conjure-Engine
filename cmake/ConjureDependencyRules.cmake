# Dependency rules between engine libraries: a library may be forbidden to reach others through its links.
#
# conjure_forbid_dependency(<target> <forbidden>...)
#
#   Fails the configure when any forbidden target is in <target>'s link interface: its LINK_LIBRARIES and
#   INTERFACE_LINK_LIBRARIES, followed through every target they name, so a forbidden library reached through
#   another library fails as one linked directly does. ALIAS names (conjure::ecs) count as the targets they alias.
#   Generator expressions are read, not evaluated, and every library one may name is followed, in every
#   configuration at once:
#   - $<LINK_ONLY:x>, $<COMPILE_ONLY:x>, $<BUILD_INTERFACE:x>, $<BUILD_LOCAL_INTERFACE:x>, $<TARGET_NAME:x> and
#     $<TARGET_NAME_IF_EXISTS:x> name x;
#   - $<LINK_LIBRARY:feature,x,y> and $<LINK_GROUP:feature,x,y> name x and y (conjure_shared links every engine
#     library as $<LINK_LIBRARY:WHOLE_ARCHIVE,...>, cmake/ConjureSharedLibrary.cmake);
#   - a condition $<cond:x> names x unless cond is the literal 0, and $<IF:cond,x,y> names x and y.
#   Any other expression ($<INSTALL_INTERFACE:...>, $<TARGET_PROPERTY:...>, $<TARGET_OBJECTS:...>) names no library,
#   and neither does a link list entry with a ';' inside an expression, which the list splits apart.
#
#   The check runs at the end of the configure (cmake_language(DEFER) on the top-level directory), when every target
#   of the build exists, so a rule may name libraries defined later than <target> or in a directory added after it.
#   A forbidden name that is not a target in this build (a module turned off by its CONJURE_WITH_* option) is
#   ignored; so is a misspelt one, which is why each rule is also recorded, exactly as written, in the global property
#   CONJURE_FORBIDDEN_DEPENDENCIES_<target> (and <target> in CONJURE_DEPENDENCY_RULES), for a configure check of its
#   own to compare (tests/ui/CMakeLists.txt holds conjure_ui's rule to its six names). The build.forbid_dependency_*
#   configure probes (tests/CMakeLists.txt) prove both outcomes: a forbidden library reached through
#   $<LINK_ONLY:...>, a WHOLE_ARCHIVE link or a configuration condition stops the configure, and the same graph with
#   only a harmless WHOLE_ARCHIVE link, a never-true $<0:...> link and a forbidden name that is no target configures.

include_guard(GLOBAL)

# _conjure_genex_split(<out> <text> <separator>)
# <text> cut at each <separator> character that is outside every $<...> it holds.
function(_conjure_genex_split out text separator)
    set(pieces "")
    set(depth 0)
    set(start 0)
    set(index 0)
    string(LENGTH "${text}" length)
    while(index LESS length)
        string(SUBSTRING "${text}" ${index} 2 pair)
        if(pair STREQUAL "$<")
            math(EXPR depth "${depth} + 1")
            math(EXPR index "${index} + 2")
            continue()
        endif()
        string(SUBSTRING "${text}" ${index} 1 character)
        if(character STREQUAL ">" AND depth GREATER 0)
            math(EXPR depth "${depth} - 1")
        elseif(character STREQUAL "${separator}" AND depth EQUAL 0)
            math(EXPR pieceLength "${index} - ${start}")
            string(SUBSTRING "${text}" ${start} ${pieceLength} piece)
            list(APPEND pieces "${piece}")
            math(EXPR start "${index} + 1")
        endif()
        math(EXPR index "${index} + 1")
    endwhile()
    string(SUBSTRING "${text}" ${start} -1 piece)
    list(APPEND pieces "${piece}")
    set(${out} "${pieces}" PARENT_SCOPE)
endfunction()

# _conjure_dependency_targets(<out> <item>)
# The real targets an entry of a link list names, empty when it names none: the libraries inside the generator
# expressions the header comment lists, each ALIAS as its aliased target; anything that is not a target (a file, a
# flag, another generator expression) nothing.
function(_conjure_dependency_targets out item)
    set(found "")
    set(pending "${item}")
    while(pending)
        list(POP_FRONT pending name)
        if(NOT name MATCHES "^\\$<(.*)>$")
            if(name STREQUAL "" OR NOT TARGET "${name}")
                continue()
            endif()
            get_target_property(aliased "${name}" ALIASED_TARGET)
            if(aliased)
                set(name "${aliased}")
            endif()
            list(APPEND found "${name}")
            continue()
        endif()
        _conjure_genex_split(parts "${CMAKE_MATCH_1}" ":")
        list(LENGTH parts partCount)
        if(partCount LESS 2)
            continue()
        endif()
        list(POP_FRONT parts head)
        list(JOIN parts ":" body)
        set(wrappers "LINK_ONLY|COMPILE_ONLY|BUILD_INTERFACE|BUILD_LOCAL_INTERFACE|TARGET_NAME|TARGET_NAME_IF_EXISTS")
        if(head MATCHES "^(${wrappers})$")
            list(APPEND pending "${body}")
        elseif(head MATCHES "^(LINK_LIBRARY|LINK_GROUP)$")
            _conjure_genex_split(arguments "${body}" ",")
            list(POP_FRONT arguments)
            list(APPEND pending ${arguments})
        elseif(head STREQUAL "IF")
            _conjure_genex_split(arguments "${body}" ",")
            list(POP_FRONT arguments)
            list(APPEND pending ${arguments})
        elseif(head MATCHES "^\\$<" OR head STREQUAL "1")
            list(APPEND pending "${body}")
        endif()
    endwhile()
    set(${out} "${found}" PARENT_SCOPE)
endfunction()

# _conjure_check_forbidden_dependencies(<target> <forbidden>...)
# The deferred half of conjure_forbid_dependency: walks the link graph breadth-first from <target>, remembering the
# path to each library, and stops the configure at the first forbidden one with that path.
function(_conjure_check_forbidden_dependencies target)
    set(forbidden "")
    foreach(name IN LISTS ARGN)
        _conjure_dependency_targets(resolved "${name}")
        list(APPEND forbidden ${resolved})
    endforeach()
    if(NOT forbidden)
        return()
    endif()

    _conjure_dependency_targets(start "${target}")
    if(NOT start)
        message(FATAL_ERROR "conjure_forbid_dependency: '${target}' is not a target")
    endif()
    set(queue "${start}")
    set(visited "${start}")
    set(_conjure_path_${start} "${start}")
    while(queue)
        list(POP_FRONT queue current)
        set(links "")
        get_target_property(type "${current}" TYPE)
        if(NOT type STREQUAL "INTERFACE_LIBRARY")
            get_target_property(direct "${current}" LINK_LIBRARIES)
            if(direct)
                list(APPEND links ${direct})
            endif()
        endif()
        get_target_property(interface "${current}" INTERFACE_LINK_LIBRARIES)
        if(interface)
            list(APPEND links ${interface})
        endif()
        foreach(item IN LISTS links)
            _conjure_dependency_targets(nextTargets "${item}")
            foreach(next IN LISTS nextTargets)
                if(next IN_LIST visited)
                    continue()
                endif()
                set(_conjure_path_${next} "${_conjure_path_${current}} -> ${next}")
                if(next IN_LIST forbidden)
                    message(FATAL_ERROR
                        "conjure_forbid_dependency: ${start} must not depend on ${next}, but it reaches it through "
                        "${_conjure_path_${next}}")
                endif()
                list(APPEND visited "${next}")
                list(APPEND queue "${next}")
            endforeach()
        endforeach()
    endwhile()
endfunction()

function(conjure_forbid_dependency target)
    if(NOT ARGN)
        message(FATAL_ERROR "conjure_forbid_dependency(${target}) names no forbidden library")
    endif()
    set_property(GLOBAL APPEND PROPERTY CONJURE_DEPENDENCY_RULES "${target}")
    set_property(GLOBAL APPEND PROPERTY "CONJURE_FORBIDDEN_DEPENDENCIES_${target}" ${ARGN})
    cmake_language(EVAL CODE "
        cmake_language(DEFER DIRECTORY \"${CMAKE_SOURCE_DIR}\" CALL
            _conjure_check_forbidden_dependencies [[${target}]] ${ARGN})
    ")
endfunction()

# conjure_require_dependency_rule(<target> <forbidden>...)
#
#   Fails the configure unless the conjure_forbid_dependency calls on <target> forbid exactly <forbidden>..., as
#   written and in any order. A rule ignores a name that is no target, so a deleted call or a misspelt name would
#   otherwise pass every build; a test directory states its module's rule here (tests/ui holds conjure_ui to its six
#   libraries). The configure probes build.dependency_rule_missing_fails_configure,
#   build.dependency_rule_misspelt_fails_configure and build.dependency_rule_matches (tests/CMakeLists.txt) prove
#   both outcomes.
function(conjure_require_dependency_rule target)
    get_property(recorded GLOBAL PROPERTY "CONJURE_FORBIDDEN_DEPENDENCIES_${target}")
    set(expected ${ARGN})
    list(SORT recorded)
    list(SORT expected)
    list(REMOVE_DUPLICATES recorded)
    list(REMOVE_DUPLICATES expected)
    if(NOT "${recorded}" STREQUAL "${expected}")
        list(JOIN expected ", " expectedText)
        list(JOIN recorded ", " recordedText)
        if(recordedText STREQUAL "")
            set(recordedText "nothing (no conjure_forbid_dependency call names it)")
        endif()
        message(FATAL_ERROR
            "conjure_require_dependency_rule: ${target} must forbid ${expectedText}, but its rule forbids "
            "${recordedText} (cmake/ConjureDependencyRules.cmake)")
    endif()
endfunction()
