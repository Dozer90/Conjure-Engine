# Third-party licence notices (docs/design/06_engine_loop.md D15, code sweep F200).
#
# Every piece of third-party software the build uses is registered once, next to its pin in
# third_party/CMakeLists.txt or a file it includes (jxl.cmake), with conjure_third_party_notice(). At the end of
# third_party/CMakeLists.txt conjure_write_third_party_notices() turns the registrations into two files of the build
# tree:
#
#   <build>/notices/third_party_notices.json   the manifest: every registered notice, whether this tree uses it and
#                                              the licence files it found. tools/third_party_notices.py builds
#                                              and checks the tracked THIRD_PARTY_NOTICES.md from it.
#   <build>/notices/THIRD_PARTY_NOTICES.txt    the runtime notices: Conjure's own NOTICE and LICENSE, then the
#                                              licence text of everything this tree links into conjure_shared and
#                                              conjure_runtime or places next to them.
#   <build>/notices/THIRD_PARTY_NOTICES.<component>.txt
#                                              the notices of one optional runtime component (a library such as
#                                              conjure_freetype that an export copies only into a game that needs
#                                              it, docs/design/19_ui_system.md 12.1.15): a heading naming the
#                                              component and its library file, then its entries in the format of
#                                              the runtime notices, numbered from 1. They are never part of
#                                              THIRD_PARTY_NOTICES.txt; the export appends the fragment of each
#                                              component it ships after a blank line.
#
# conjure_ship_third_party_notices(<target>) copies the runtime notices and every component's fragment next to an
# executable as declared build outputs (runtime/CMakeLists.txt does for conjure_runtime), and export step 5 copies
# the files from there into a game whenever it copies the runtime (engine/src/engine/export_pipeline.cpp).
#
# conjure_check_third_party_pins(<file>...) keeps the pins the notices name verifiable (code sweep F772): it fails the
# configure when a FetchContent_Declare() in one of the files fetches anything but an archive checked by SHA-256, or
# when one of them fetches with ExternalProject_Add() or the direct form of FetchContent_Populate(), which the notices
# do not see. third_party/CMakeLists.txt runs it on itself and the files it includes before it makes the first
# dependency available.
#
#   conjure_third_party_notice(<id>
#       NAME       <display name>
#       LICENSE_ID <SPDX expression, or a short name for terms SPDX does not list>
#       SCOPE      <RUNTIME | EDITOR | BUILD>
#       [VERSION <pin>]                 the pin of the dependency: the tag the comment "# tag <name>" on the line
#                                       of its FetchContent_Declare names, or without one the name of the archive
#                                       its URL downloads (the commit); checked against the FetchContent_Declare
#                                       of <FETCH> when that call is in the file that registers the notice
#       [URL     <where the software comes from>]
#       [NOTE    <one or more sentences printed with the entry>]
#       [FETCH   <FetchContent name>]   LICENSE_FILES are relative to its source directory, and the notice is used
#                                       by this tree only when the content was populated
#       [USED    <bool>]                default TRUE; FALSE marks software this configuration does not link
#       [LICENSE_FILES <file>...]       the licence text as its authors publish it; a used notice whose file is
#                                       missing fails the configure. Without FETCH: relative to the registering
#                                       directory, or absolute (with FETCH too: a text kept in the tree). An
#                                       absolute file is labelled relative to the registering directory, or by its
#                                       file name outside it.
#       [HOST_PROVIDED]                software found on the build machine instead of pinned (the .NET
#                                       installation): no FETCH, VERSION or LICENSE_FILES, and its licence text
#                                       is never part of the tracked THIRD_PARTY_NOTICES.md
#       [HOST_VERSION <version>]        with HOST_PROVIDED: the version found on this machine
#       [HOST_FILES <file>...]          with HOST_PROVIDED: absolute paths of the licence files of that
#                                       installation; those that exist are written into the runtime notices
#       [COMPONENT <component>]         with SCOPE RUNTIME only: the software ships in the optional runtime
#                                       component conjure_<component>, so its entry goes to that component's
#                                       fragment instead of the runtime notices
#   )
#
# Scopes: RUNTIME is linked into conjure_shared or conjure_runtime, or shipped as a file next to them. EDITOR is
# linked into conjure_shared and conjure_editor in a tree that builds the editor, so it is part of the runtime
# notices of such a tree and of no Distribution build. BUILD is a build or test tool and reaches no binary that
# ships.
#
# The runtime notices are written with the platform's line endings (file(WRITE) is a text-mode write), so the file
# opens in any editor of the platform the game was built for. Licence files are read as bytes: UTF-8 stays UTF-8.

include_guard(GLOBAL)

include(FetchContent)

# Registers one notice (see the file comment). Nothing is read here: whether the notice is used and where its
# licence files are is decided in conjure_write_third_party_notices(), after every dependency was made available.
function(conjure_third_party_notice id)
    # An empty VERSION or HOST_VERSION is meant (a pin this tree does not know): CMake 3.31 and later would warn
    # about the keyword without a value unless the policy says that it defines an empty variable.
    if(POLICY CMP0174)
        cmake_policy(SET CMP0174 NEW)
    endif()
    set(oneValueArgs NAME LICENSE_ID SCOPE VERSION URL NOTE FETCH USED HOST_VERSION COMPONENT)
    set(multiValueArgs LICENSE_FILES HOST_FILES)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "HOST_PROVIDED" "${oneValueArgs}" "${multiValueArgs}")

    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "conjure_third_party_notice(${id}): unknown arguments: ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT id MATCHES "^[a-z][a-z0-9_]*$")
        message(FATAL_ERROR "conjure_third_party_notice(${id}): the id is lower-case letters, digits and '_'")
    endif()
    foreach(required IN ITEMS NAME LICENSE_ID SCOPE)
        if(NOT ARG_${required})
            message(FATAL_ERROR "conjure_third_party_notice(${id}): ${required} is required")
        endif()
    endforeach()
    if(NOT ARG_SCOPE MATCHES "^(RUNTIME|EDITOR|BUILD)$")
        message(FATAL_ERROR "conjure_third_party_notice(${id}): SCOPE is RUNTIME, EDITOR or BUILD, not '${ARG_SCOPE}'")
    endif()
    if(DEFINED ARG_COMPONENT)
        if(NOT ARG_SCOPE STREQUAL "RUNTIME")
            message(FATAL_ERROR
                "conjure_third_party_notice(${id}): COMPONENT names a runtime component, so it needs SCOPE RUNTIME, "
                "not '${ARG_SCOPE}'")
        endif()
        if(NOT ARG_COMPONENT MATCHES "^[a-z][a-z0-9_]*$")
            message(FATAL_ERROR
                "conjure_third_party_notice(${id}): the COMPONENT '${ARG_COMPONENT}' is lower-case letters, digits "
                "and '_'")
        endif()
    endif()
    # The texts become one line of the runtime notices and a JSON string of the manifest each.
    foreach(text IN ITEMS NAME LICENSE_ID VERSION URL NOTE HOST_VERSION)
        if("${ARG_${text}}" MATCHES "[\r\n;|]")
            message(FATAL_ERROR "conjure_third_party_notice(${id}): ${text} must not hold a line break, ';' or '|'")
        endif()
    endforeach()
    if(ARG_HOST_PROVIDED AND (ARG_FETCH OR ARG_VERSION OR ARG_LICENSE_FILES))
        message(FATAL_ERROR
            "conjure_third_party_notice(${id}): HOST_PROVIDED software is not pinned, so it has no FETCH, VERSION "
            "or LICENSE_FILES")
    endif()
    if(NOT ARG_HOST_PROVIDED AND (ARG_HOST_FILES OR ARG_HOST_VERSION))
        message(FATAL_ERROR "conjure_third_party_notice(${id}): HOST_FILES and HOST_VERSION need HOST_PROVIDED")
    endif()
    if(NOT ARG_LICENSE_FILES AND NOT ARG_NOTE)
        message(FATAL_ERROR
            "conjure_third_party_notice(${id}): a notice without LICENSE_FILES needs a NOTE that says which terms "
            "apply")
    endif()
    # USED followed by nothing is what an unset or empty variable expands to: not used.
    if("USED" IN_LIST ARG_KEYWORDS_MISSING_VALUES)
        set(ARG_USED FALSE)
    elseif(NOT DEFINED ARG_USED)
        set(ARG_USED TRUE)
    endif()

    get_property(ids GLOBAL PROPERTY CONJURE_NOTICE_IDS)
    if("${id}" IN_LIST ids)
        message(FATAL_ERROR "conjure_third_party_notice(${id}): registered twice")
    endif()
    set_property(GLOBAL APPEND PROPERTY CONJURE_NOTICE_IDS "${id}")
    set(fields NAME LICENSE_ID SCOPE VERSION URL NOTE FETCH USED HOST_PROVIDED HOST_VERSION LICENSE_FILES HOST_FILES
        COMPONENT)
    foreach(field IN LISTS fields)
        set_property(GLOBAL PROPERTY "CONJURE_NOTICE_${id}_${field}" "${ARG_${field}}")
    endforeach()
    set_property(GLOBAL PROPERTY "CONJURE_NOTICE_${id}_LIST_FILE" "${CMAKE_CURRENT_LIST_FILE}")
    set_property(GLOBAL PROPERTY "CONJURE_NOTICE_${id}_DIRECTORY" "${CMAKE_CURRENT_SOURCE_DIR}")
endfunction()

# Sets <outVariable> to the text of a licence file as the notices print it: no byte order mark, LF line ends, no
# blank lines before the first line (its indentation is kept: the Apache licence centres its title) and no white
# space after the last one.
function(_conjure_notice_read_text outVariable path)
    file(READ "${path}" text)
    string(ASCII 239 187 191 byteOrderMark)
    string(FIND "${text}" "${byteOrderMark}" markPosition)
    if(markPosition EQUAL 0)
        string(SUBSTRING "${text}" 3 -1 text)
    endif()
    string(REPLACE "\r\n" "\n" text "${text}")
    string(REPLACE "\r" "\n" text "${text}")
    string(REGEX REPLACE "^([ \t]*\n)+" "" text "${text}")
    string(REGEX REPLACE "[ \t\n]+$" "" text "${text}")
    set(${outVariable} "${text}" PARENT_SCOPE)
endfunction()

# Sets <outVariable> to <text> broken into lines of at most <width> columns at its spaces (a longer word stays
# whole). The text is a registered NOTE: one line without ';', so its words can be walked as a list.
function(_conjure_notice_wrap outVariable text width)
    string(REPLACE " " ";" words "${text}")
    set(wrapped "")
    set(line "")
    foreach(word IN LISTS words)
        if(line STREQUAL "")
            set(line "${word}")
            continue()
        endif()
        string(LENGTH "${line} ${word}" length)
        if(length GREATER width)
            string(APPEND wrapped "${line}\n")
            set(line "${word}")
        else()
            string(APPEND line " ${word}")
        endif()
    endforeach()
    set(${outVariable} "${wrapped}${line}" PARENT_SCOPE)
endfunction()

# Sets <outVariable> to <text> as the inside of a JSON string. The registered texts hold no line break (checked on
# registration) and paths are CMake paths, so the two characters JSON reserves are all there is to escape.
function(_conjure_notice_json_string outVariable text)
    string(REPLACE "\\" "\\\\" text "${text}")
    string(REPLACE "\"" "\\\"" text "${text}")
    set(${outVariable} "${text}" PARENT_SCOPE)
endfunction()

# Sets <outVariable> to the regular expression of a call of <command>: CMake compares command names without regard
# to case and allows blanks before the '(' (fetchcontent_declare (x ...) declares x), so the pattern does too. It
# holds no group of its own, and it does not check what precedes the name; callers put "(^|[^A-Za-z0-9_])" first.
function(_conjure_notice_command_pattern outVariable command)
    string(TOUPPER "${command}" upper)
    string(TOLOWER "${command}" lower)
    string(LENGTH "${command}" length)
    math(EXPR last "${length} - 1")
    set(pattern "")
    foreach(index RANGE ${last})
        string(SUBSTRING "${upper}" ${index} 1 upperCharacter)
        string(SUBSTRING "${lower}" ${index} 1 lowerCharacter)
        if(upperCharacter STREQUAL lowerCharacter)
            string(APPEND pattern "${upperCharacter}")
        else()
            string(APPEND pattern "[${upperCharacter}${lowerCharacter}]")
        endif()
    endforeach()
    set(${outVariable} "${pattern}[ \t]*\\(" PARENT_SCOPE)
endfunction()

# Fails the configure when the notice names a VERSION other than the pin its dependency is declared with: the tag
# that the comment "# tag <name>" on the FetchContent_Declare line names, or without one the name of the archive its
# URL downloads (<commit> for a GitHub archive/<commit>.tar.gz). Only a FetchContent_Declare in the file that
# registered the notice can be compared, and only a URL written out: one built from variables (third_party/jxl.cmake)
# is not, so those notices read the variables the URLs read. Comments are no declarations and hold no arguments: an
# older declaration kept as a comment is not compared, and a ')' in a comment does not end the declaration. Whether
# the tag still points at the commit of the URL cannot be checked without the network; the SHA-256 of the archive
# (conjure_check_third_party_pins) holds the content to that commit whatever the tag does later.
function(_conjure_notice_check_pin id fetch version listFile)
    _conjure_notice_command_pattern(declarePattern FetchContent_Declare)
    file(READ "${listFile}" listText)
    string(REGEX REPLACE "(^|\n)[ \t]*#[^\n]*" "\\1" listText "${listText}")
    string(REGEX REPLACE "(^|[ \t\r\n])#[^\n]*" "\\1" code "${listText}")
    string(REGEX MATCH "(^|[^A-Za-z0-9_])${declarePattern}[ \t\r\n]*${fetch}[ \t\r\n)][^)]*" declaration "${code}")
    if(NOT declaration)
        return()
    endif()
    set(pinKind "tag")
    set(pin "")
    if(listText MATCHES "(^|\n)[ \t]*${declarePattern}[ \t]*${fetch}[ \t]+#[ \t]*tag[ \t]+([^ \t\r\n]+)")
        set(pin "${CMAKE_MATCH_2}")
    elseif(declaration MATCHES "[ \t\r\n]URL[ \t\r\n]+([^ \t\r\n]+)")
        set(pinKind "archive")
        string(REGEX REPLACE "^.*/" "" pin "${CMAKE_MATCH_1}")
        string(REGEX REPLACE "[.](tar[.]gz|tar[.]bz2|tar[.]xz|tgz|zip)$" "" pin "${pin}")
    endif()
    if(pin STREQUAL "" OR pin MATCHES "[$]")
        return()
    endif()
    if(NOT pin STREQUAL version)
        message(FATAL_ERROR
            "conjure_third_party_notice(${id}): VERSION '${version}' is not the ${pinKind} '${pin}' that "
            "${listFile} declares for ${fetch}. Change the VERSION with the pin, then regenerate "
            "THIRD_PARTY_NOTICES.md (python tools/third_party_notices.py --build-dir <build tree>).")
    endif()
endfunction()

# Sets <outVariable> to <text> with its comments replaced by a blank: a bracket comment ("#[[ ... ]]", "#[=[ ... ]=]"
# and so on, which may span lines and be followed by more arguments on its line) up to its closing bracket, and any
# other comment up to the end of its line. A '#' starts a comment at the start of the text or after a blank only: one
# inside a word (a URL fragment) does not, and neither does one inside a quoted argument after a blank, which is read
# as a comment too. Read from left to right, so that a "#[[" inside a line comment opens nothing.
function(_conjure_notice_strip_comments outVariable text)
    set(kept "")
    while(TRUE)
        string(REGEX MATCH "(^|[ \t\r\n])#" found "${text}")
        if(found STREQUAL "")
            break()
        endif()
        # The leftmost match is the first place its text occurs.
        string(FIND "${text}" "${found}" foundAt)
        string(LENGTH "${found}" foundLength)
        math(EXPR hashAt "${foundAt} + ${foundLength} - 1")
        string(SUBSTRING "${text}" 0 ${hashAt} before)
        string(SUBSTRING "${text}" ${hashAt} -1 comment)
        string(APPEND kept "${before} ")
        if(comment MATCHES "^#\\[(=*)\\[")
            string(LENGTH "${CMAKE_MATCH_0}" openingLength)
            set(closing "]${CMAKE_MATCH_1}]")
            string(SUBSTRING "${comment}" ${openingLength} -1 body)
            string(FIND "${body}" "${closing}" closingAt)
            if(closingAt EQUAL -1)
                # CMake refuses an unterminated bracket comment; nothing after it is read.
                set(text "")
            else()
                string(LENGTH "${closing}" closingLength)
                math(EXPR afterAt "${closingAt} + ${closingLength}")
                string(SUBSTRING "${body}" ${afterAt} -1 text)
            endif()
        else()
            string(FIND "${comment}" "\n" lineEnd)
            if(lineEnd EQUAL -1)
                set(text "")
            else()
                string(SUBSTRING "${comment}" ${lineEnd} -1 text)
            endif()
        endif()
    endwhile()
    set(${outVariable} "${kept}${text}" PARENT_SCOPE)
endfunction()

# Fails the configure when a file fetches a dependency other than through a FetchContent_Declare() that pins it to
# an archive checked by SHA-256 (code sweep F772). Each declaration names a URL and URL_HASH SHA256=<64 hex digits>,
# and none fetches from a version control system (a GIT_, SVN_, HG_ or CVS_ option, whose tags can move) or
# downloads with a DOWNLOAD_COMMAND of its own, which no hash checks. ExternalProject_Add() and the direct form of
# FetchContent_Populate() (a name followed by download options) are refused whatever they name: the notices see
# only FetchContent_Declare(). cmake_language() is refused in every form: CALL, EVAL and DEFER run commands this
# check cannot read. The check holds the bytes of the archive, not the form of its URL: a release-tag archive with
# its hash passes as a commit archive does. Command names are matched without regard to case, as CMake reads them,
# and a quoted argument as the unquoted one ("GIT_TAG" is GIT_TAG). Comments are not read
# (_conjure_notice_strip_comments): a commented-out declaration is none, a bracket comment hides no argument after
# it, and the "# tag <name>" comment beside a pin is no pin. A call is read up to its first ')', so its arguments
# hold none. Downloads written as other commands (file(DOWNLOAD), execute_process) are not looked for. Call it before
# the first dependency is made available, so that nothing unchecked is downloaded.
function(conjure_check_third_party_pins)
    if(ARGC EQUAL 0)
        message(FATAL_ERROR "conjure_check_third_party_pins: name the files that declare dependencies")
    endif()
    string(REPEAT "[0-9a-fA-F]" 64 sha256Pattern)
    set(boundary "(^|[^A-Za-z0-9_])")
    _conjure_notice_command_pattern(declarePattern FetchContent_Declare)
    _conjure_notice_command_pattern(populatePattern FetchContent_Populate)
    _conjure_notice_command_pattern(externalPattern ExternalProject_Add)
    _conjure_notice_command_pattern(languagePattern cmake_language)
    foreach(listFile IN LISTS ARGN)
        if(NOT EXISTS "${listFile}" OR IS_DIRECTORY "${listFile}")
            message(FATAL_ERROR "conjure_check_third_party_pins: '${listFile}' is not a file")
        endif()
        file(READ "${listFile}" listText)
        _conjure_notice_strip_comments(listText "${listText}")
        # A ';' would split the lists of calls below; CMake reads it as a separator of arguments anyway. A quote
        # only groups an argument, which the checks below read the same way unquoted.
        string(REPLACE ";" " " listText "${listText}")
        string(REPLACE "\"" " " listText "${listText}")

        if(listText MATCHES "${boundary}${languagePattern}")
            message(FATAL_ERROR
                "third-party pins: ${listFile} calls cmake_language(), which can run a download command that "
                "neither this check nor the licence notices read. Call FetchContent_Declare() directly, pinned to "
                "an archive and its SHA-256 (third_party/CMakeLists.txt says how).")
        endif()

        string(REGEX MATCHALL "${boundary}(${populatePattern}|${externalPattern})[^)]*" others "${listText}")
        foreach(other IN LISTS others)
            string(REGEX REPLACE "^[^A-Za-z_]?[A-Za-z_]+[ \t]*\\([ \t\r\n]*" "" arguments "${other}")
            string(REGEX MATCH "^[^ \t\r\n]*" name "${arguments}")
            # Cut by length: a REGEX REPLACE anchored at '^' matches again at the start of what it leaves.
            string(LENGTH "${name}" nameLength)
            string(SUBSTRING "${arguments}" ${nameLength} -1 arguments)
            string(STRIP "${arguments}" arguments)
            if(other MATCHES "${externalPattern}")
                set(command "ExternalProject_Add")
            elseif(NOT arguments STREQUAL "")
                set(command "the direct form of FetchContent_Populate")
            else()
                # FetchContent_Populate(<name>) populates a declaration, which is checked on its own.
                continue()
            endif()
            message(FATAL_ERROR
                "third-party pins: ${listFile} fetches ${name} with ${command}, which neither this check nor the "
                "licence notices read. Declare it with FetchContent_Declare(), pinned to an archive and its SHA-256 "
                "(third_party/CMakeLists.txt says how), and make it available with FetchContent_MakeAvailable().")
        endforeach()

        string(REGEX MATCHALL "${boundary}${declarePattern}[^)]*" declarations "${listText}")
        foreach(declaration IN LISTS declarations)
            string(REGEX REPLACE "^[^A-Za-z_]?[A-Za-z_]+[ \t]*\\([ \t\r\n]*" "" arguments "${declaration}")
            string(REGEX MATCH "^[^ \t\r\n]*" name "${arguments}")
            string(LENGTH "${name}" nameLength)
            string(SUBSTRING "${arguments}" ${nameLength} -1 arguments)
            set(problem "")
            if(arguments MATCHES "[ \t\r\n]((GIT|SVN|HG|CVS)_[A-Z_]+|DOWNLOAD_COMMAND)([ \t\r\n]|$)")
                set(problem "it downloads with ${CMAKE_MATCH_1}, which no hash checks")
            elseif(NOT arguments MATCHES "[ \t\r\n]URL[ \t\r\n]+[^ \t\r\n]")
                set(problem "it names no URL")
            elseif(NOT arguments MATCHES "[ \t\r\n]URL_HASH[ \t\r\n]+SHA256=${sha256Pattern}([ \t\r\n]|$)")
                set(problem "it names no URL_HASH SHA256=<64 hex digits>")
            endif()
            if(problem STREQUAL "")
                continue()
            endif()
            message(FATAL_ERROR
                "third-party pins: ${listFile} declares ${name} without pinning it to a hashed archive: ${problem}. "
                "Name an archive as URL, for a GitHub dependency the archive of the pinned commit "
                "(https://github.com/<owner>/<repo>/archive/<commit>.tar.gz), and its SHA-256 as URL_HASH "
                "SHA256=<hash>, with the release tag as the comment \"# tag <name>\" on the FetchContent_Declare line "
                "(third_party/CMakeLists.txt says how).")
        endforeach()
    endforeach()
endfunction()

# Resolves one registered notice against this configuration: whether the tree uses it, and the licence files that
# exist. <outFiles> and <outHostFiles> are lists of "<label>|<absolute path>", the label being the path as it
# was registered (an absolute one relative to the registering directory, or its file name outside it).
function(_conjure_notice_resolve id outUsed outFiles outHostFiles)
    foreach(field IN ITEMS NAME VERSION FETCH USED LICENSE_FILES HOST_FILES LIST_FILE DIRECTORY)
        get_property(${field} GLOBAL PROPERTY "CONJURE_NOTICE_${id}_${field}")
    endforeach()

    set(used FALSE)
    if(USED)
        set(used TRUE)
    endif()
    set(baseDirectory "${DIRECTORY}")
    if(FETCH)
        _conjure_notice_check_pin("${id}" "${FETCH}" "${VERSION}" "${LIST_FILE}")
        FetchContent_GetProperties(${FETCH} SOURCE_DIR fetchedDirectory POPULATED fetchPopulated)
        if(NOT fetchPopulated)
            set(used FALSE)
        endif()
        set(baseDirectory "${fetchedDirectory}")
    endif()

    set(files "")
    if(used)
        foreach(file IN LISTS LICENSE_FILES)
            cmake_path(ABSOLUTE_PATH file BASE_DIRECTORY "${baseDirectory}" NORMALIZE OUTPUT_VARIABLE path)
            if(NOT EXISTS "${path}" OR IS_DIRECTORY "${path}")
                message(FATAL_ERROR
                    "conjure_third_party_notice(${id}): the licence file '${path}' of ${NAME} does not exist. A "
                    "new pin may have renamed it: name the file that carries the licence text now.")
            endif()
            # A file kept in the tree (absolute, since FETCH reads relative paths in the fetched sources) is named
            # from the registering directory, never by a path of this machine: the label is part of the tracked
            # THIRD_PARTY_NOTICES.md.
            set(label "${file}")
            if(IS_ABSOLUTE "${file}")
                cmake_path(IS_PREFIX DIRECTORY "${path}" NORMALIZE insideDirectory)
                if(insideDirectory)
                    cmake_path(RELATIVE_PATH path BASE_DIRECTORY "${DIRECTORY}" OUTPUT_VARIABLE label)
                else()
                    cmake_path(GET path FILENAME label)
                endif()
            endif()
            list(APPEND files "${label}|${path}")
        endforeach()
    endif()

    set(hostFiles "")
    if(used)
        foreach(file IN LISTS HOST_FILES)
            if(EXISTS "${file}" AND NOT IS_DIRECTORY "${file}")
                cmake_path(GET file FILENAME label)
                list(APPEND hostFiles "${label}|${file}")
            endif()
        endforeach()
        if(HOST_FILES AND NOT hostFiles)
            message(WARNING
                "third-party notices: none of the licence files of ${NAME} was found on this machine (looked for "
                "${HOST_FILES}). The runtime notices name the software and where its terms are published, without "
                "the text.")
        endif()
    endif()

    set(${outUsed} "${used}" PARENT_SCOPE)
    set(${outFiles} "${files}" PARENT_SCOPE)
    set(${outHostFiles} "${hostFiles}" PARENT_SCOPE)
endfunction()

# Writes <content> to <path> through a scratch copy, so that a configure that changes nothing leaves the file's
# time stamp, and with it every build step that depends on the file, alone.
function(_conjure_notice_write_if_changed path content)
    file(WRITE "${path}.in" "${content}")
    configure_file("${path}.in" "${path}" COPYONLY)
endfunction()

# Writes the manifest and the runtime notices of this configuration (see the file comment) and publishes their
# paths as the global properties CONJURE_NOTICES_MANIFEST and CONJURE_NOTICES_FILE. Call it once, after every
# dependency was made available, from the file that declares them: a FetchContent_Declare there (not in a file it
# includes) that no notice names as FETCH fails the configure.
function(conjure_write_third_party_notices)
    get_property(written GLOBAL PROPERTY CONJURE_NOTICES_FILE SET)
    if(written)
        message(FATAL_ERROR "conjure_write_third_party_notices: called twice")
    endif()
    set(ownNotice "${PROJECT_SOURCE_DIR}/NOTICE")
    set(ownLicence "${PROJECT_SOURCE_DIR}/LICENSE")
    foreach(file IN ITEMS "${ownNotice}" "${ownLicence}")
        if(NOT EXISTS "${file}")
            message(FATAL_ERROR "third-party notices: '${file}' is missing; the runtime notices open with it")
        endif()
    endforeach()

    # Entries in the order of their names, without regard to case; the manifest keeps the order for the tool.
    get_property(ids GLOBAL PROPERTY CONJURE_NOTICE_IDS)
    set(keys "")
    foreach(id IN LISTS ids)
        get_property(name GLOBAL PROPERTY "CONJURE_NOTICE_${id}_NAME")
        string(TOLOWER "${name}" key)
        list(APPEND keys "${key}|${id}")
    endforeach()
    list(SORT keys)

    # A rule of '=': licence texts draw their own rules with '-'.
    set(rule "================================================================================")
    set(contents "   1. Conjure Engine ${PROJECT_VERSION} (Apache-2.0)\n")
    _conjure_notice_read_text(ownNoticeText "${ownNotice}")
    _conjure_notice_read_text(ownLicenceText "${ownLicence}")
    set(body "${rule}\n1. Conjure Engine ${PROJECT_VERSION}\n   Licence: Apache-2.0\n${rule}\n\n")
    string(APPEND body "${ownNoticeText}\n\n${ownLicenceText}\n")
    set(manifestEntries "")
    set(shippedCount 1)
    # Per component: the count, the list of contents and the body of its fragment.
    set(components "")

    foreach(key IN LISTS keys)
        string(REGEX REPLACE "^.*\\|" "" id "${key}")
        foreach(field IN ITEMS NAME LICENSE_ID SCOPE VERSION URL NOTE HOST_PROVIDED HOST_VERSION COMPONENT)
            get_property(${field} GLOBAL PROPERTY "CONJURE_NOTICE_${id}_${field}")
        endforeach()
        _conjure_notice_resolve("${id}" used files hostFiles)
        set(hostProvided FALSE)
        if(HOST_PROVIDED)
            set(hostProvided TRUE)
        endif()

        set(shipped FALSE)
        if(used AND (SCOPE STREQUAL "RUNTIME" OR (SCOPE STREQUAL "EDITOR" AND CONJURE_BUILD_EDITOR)))
            set(shipped TRUE)
        endif()

        # The manifest entry.
        string(TOLOWER "${SCOPE}" scopeName)
        set(jsonFlags "")
        foreach(flag IN ITEMS used shipped hostProvided)
            if(${flag})
                list(APPEND jsonFlags "\"${flag}\": true")
            else()
                list(APPEND jsonFlags "\"${flag}\": false")
            endif()
        endforeach()
        list(JOIN jsonFlags ", " jsonFlags)
        set(entry "    {\n      \"id\": \"${id}\"")
        foreach(member IN ITEMS name:NAME version:VERSION license:LICENSE_ID url:URL note:NOTE)
            string(REGEX REPLACE "^.*:" "" field "${member}")
            string(REGEX REPLACE ":.*$" "" member "${member}")
            _conjure_notice_json_string(value "${${field}}")
            string(APPEND entry ",\n      \"${member}\": \"${value}\"")
        endforeach()
        string(APPEND entry ",\n      \"scope\": \"${scopeName}\",\n      ${jsonFlags}")
        if(COMPONENT)
            string(APPEND entry ",\n      \"component\": \"${COMPONENT}\"")
        endif()
        foreach(group IN ITEMS files hostFiles)
            set(jsonFiles "")
            foreach(file IN LISTS ${group})
                string(REGEX REPLACE "\\|.*$" "" label "${file}")
                string(REGEX REPLACE "^[^|]*\\|" "" path "${file}")
                _conjure_notice_json_string(label "${label}")
                _conjure_notice_json_string(path "${path}")
                list(APPEND jsonFiles "{\"label\": \"${label}\", \"path\": \"${path}\"}")
            endforeach()
            list(JOIN jsonFiles ",\n        " jsonFiles)
            if(jsonFiles)
                string(APPEND entry ",\n      \"${group}\": [\n        ${jsonFiles}\n      ]")
            else()
                string(APPEND entry ",\n      \"${group}\": []")
            endif()
        endforeach()
        string(APPEND entry "\n    }")
        list(APPEND manifestEntries "${entry}")

        if(NOT shipped)
            continue()
        endif()

        # The entry of the runtime notices, or of its component's fragment, numbered within the file it is in.
        if(COMPONENT)
            if(NOT COMPONENT IN_LIST components)
                list(APPEND components "${COMPONENT}")
                set(componentCount_${COMPONENT} 0)
                set(componentContents_${COMPONENT} "")
                set(componentBody_${COMPONENT} "")
            endif()
            math(EXPR componentCount_${COMPONENT} "${componentCount_${COMPONENT}} + 1")
            set(entryNumber ${componentCount_${COMPONENT}})
        else()
            math(EXPR shippedCount "${shippedCount} + 1")
            set(entryNumber ${shippedCount})
        endif()
        set(entryContents "")
        set(entryBody "")
        set(title "${NAME}")
        if(VERSION)
            string(APPEND title " ${VERSION}")
        elseif(HOST_VERSION)
            string(APPEND title " ${HOST_VERSION}")
        endif()
        if(entryNumber LESS 10)
            string(APPEND entryContents " ")
        endif()
        string(APPEND entryContents "  ${entryNumber}. ${title} (${LICENSE_ID})\n")
        string(APPEND entryBody "\n${rule}\n${entryNumber}. ${title}\n   Licence: ${LICENSE_ID}\n")
        if(URL)
            string(APPEND entryBody "   Source:  ${URL}\n")
        endif()
        string(APPEND entryBody "${rule}\n")
        if(NOTE)
            _conjure_notice_wrap(wrappedNote "${NOTE}" 100)
            string(APPEND entryBody "\n${wrappedNote}\n")
        endif()
        if(hostFiles)
            string(APPEND entryBody
                "\nThe text below comes from the installation on the machine that built these files.\n")
        endif()
        set(texts ${files} ${hostFiles})
        list(LENGTH texts textCount)
        foreach(file IN LISTS texts)
            string(REGEX REPLACE "\\|.*$" "" label "${file}")
            string(REGEX REPLACE "^[^|]*\\|" "" path "${file}")
            _conjure_notice_read_text(text "${path}")
            if(textCount GREATER 1)
                string(APPEND entryBody "\n[${label}]\n")
            endif()
            string(APPEND entryBody "\n${text}\n")
        endforeach()
        if(textCount EQUAL 0 AND URL)
            string(APPEND entryBody "\nThe terms are published at ${URL} and are not reproduced here.\n")
        endif()
        if(COMPONENT)
            string(APPEND componentContents_${COMPONENT} "${entryContents}")
            string(APPEND componentBody_${COMPONENT} "${entryBody}")
        else()
            string(APPEND contents "${entryContents}")
            string(APPEND body "${entryBody}")
        endif()
    endforeach()

    # Every dependency the calling file pins needs a notice that names it as FETCH: one declared without would
    # pass every other check while its licence never reaches the notices. Names are compared as FetchContent
    # does, and the command name as CMake reads it, without regard to case; whole-line comments are not
    # declarations. Only the calling file is scanned, not
    # a file it includes: third_party/jxl.cmake declares libjxl and, inside libjxl's tree, libjxl_highway,
    # libjxl_brotli and libjxl_skcms, whose notices all name FETCH libjxl (a clone declares none of the three), so a
    # scan of it would have to accept those three names; tests/third_party checks that its four notices ship.
    set(fetchNames "")
    foreach(id IN LISTS ids)
        get_property(fetch GLOBAL PROPERTY "CONJURE_NOTICE_${id}_FETCH")
        if(fetch)
            string(TOLOWER "${fetch}" fetch)
            list(APPEND fetchNames "${fetch}")
        endif()
    endforeach()
    file(READ "${CMAKE_CURRENT_LIST_FILE}" declaringText)
    string(REGEX REPLACE "(^|\n)[ \t]*#[^\n]*" "\\1" declaringText "${declaringText}")
    _conjure_notice_command_pattern(declarePattern FetchContent_Declare)
    string(REGEX MATCHALL "(^|[^A-Za-z0-9_])${declarePattern}[ \t\r\n]*[A-Za-z0-9_.+-]+" declarations
        "${declaringText}")
    foreach(declaration IN LISTS declarations)
        string(REGEX REPLACE "^[^A-Za-z_]?[A-Za-z_]+[ \t]*\\([ \t\r\n]*" "" declared "${declaration}")
        string(TOLOWER "${declared}" declaredKey)
        if(NOT declaredKey IN_LIST fetchNames)
            message(FATAL_ERROR
                "third-party notices: ${CMAKE_CURRENT_LIST_FILE} declares the dependency ${declared} and no "
                "conjure_third_party_notice() names it as FETCH. Register its licence beside the pin, then "
                "regenerate THIRD_PARTY_NOTICES.md (python tools/third_party_notices.py --build-dir <build tree>).")
        endif()
    endforeach()

    set(header "Third-party notices\n===================\n\n")
    string(APPEND header
        "The Conjure engine files in this folder (conjure_runtime, the conjure_shared library, the shaders and, in\n"
        "a game with scripts, the Conjure assemblies under managed/) contain or were built from the software\n"
        "listed below. Each entry names the software, where it comes from and its licence, followed by the\n"
        "licence text as its authors publish it. The build of the engine that produced these files wrote this\n"
        "list, so it names what that build linked. Software the game adds on its own (game modules, assets,\n"
        "NuGet packages) is not part of it. Entries under an \"Optional component\" heading at the end name engine\n"
        "libraries that the export placed in this folder because the game needs them.\n\n")
    # The two names are spelled here and nowhere else in the build. This file is included once (include_guard), so
    # a variable set at its top would exist only in the directory that included it first. Export step 5 looks for
    # the first name (export_pipeline::NOTICES_FILE_NAME), tools/third_party_notices.py for the second.
    set(noticesFile "${PROJECT_BINARY_DIR}/notices/THIRD_PARTY_NOTICES.txt")
    set(manifestFile "${PROJECT_BINARY_DIR}/notices/third_party_notices.json")
    _conjure_notice_write_if_changed("${noticesFile}" "${header}${contents}\n${body}")

    # One fragment per component that has a shipped entry, and none left from an earlier configure. The export
    # appends a fragment after the base file and a blank line, so a fragment opens with its rule-framed heading.
    set(fragmentFiles "")
    list(SORT components)
    foreach(component IN LISTS components)
        set(libraryFile "${CMAKE_SHARED_LIBRARY_PREFIX}conjure_${component}${CMAKE_SHARED_LIBRARY_SUFFIX}")
        set(fragment "${rule}\nOptional component: conjure_${component} (${libraryFile})\n${rule}\n\n")
        string(APPEND fragment
            "The software below is part of ${libraryFile}, which the export placed in this folder because the\n"
            "game needs it.\n\n${componentContents_${component}}${componentBody_${component}}")
        set(fragmentFile "${PROJECT_BINARY_DIR}/notices/THIRD_PARTY_NOTICES.${component}.txt")
        _conjure_notice_write_if_changed("${fragmentFile}" "${fragment}")
        list(APPEND fragmentFiles "${fragmentFile}")
    endforeach()
    file(GLOB writtenFragments "${PROJECT_BINARY_DIR}/notices/THIRD_PARTY_NOTICES.*.txt")
    foreach(written IN LISTS writtenFragments)
        if(NOT written IN_LIST fragmentFiles)
            file(REMOVE "${written}" "${written}.in")
        endif()
    endforeach()

    list(JOIN manifestEntries ",\n" manifestEntries)
    _conjure_notice_json_string(sourceDirectory "${PROJECT_SOURCE_DIR}")
    set(manifest "{\n  \"version\": 1,\n  \"sourceDirectory\": \"${sourceDirectory}\",\n")
    string(APPEND manifest "  \"notices\": [\n${manifestEntries}\n  ]\n}\n")
    _conjure_notice_write_if_changed("${manifestFile}" "${manifest}")

    set_property(GLOBAL PROPERTY CONJURE_NOTICES_FILE "${noticesFile}")
    set_property(GLOBAL PROPERTY CONJURE_NOTICES_COMPONENT_FILES "${fragmentFiles}")
    set_property(GLOBAL PROPERTY CONJURE_NOTICES_MANIFEST "${manifestFile}")
    list(LENGTH ids registeredCount)
    math(EXPR thirdPartyCount "${shippedCount} - 1")
    message(STATUS "third-party notices: Conjure's own and ${thirdPartyCount} of the ${registeredCount} registered "
                   "entries are in ${noticesFile}")
endfunction()

# Places the runtime notices and every component's fragment next to <target>'s executable as declared outputs of the
# build: a file is there when the target is built, returns when it was deleted, and follows a configure that changed
# its content. A fragment whose registration is removed leaves <build>/notices/, but its copy next to the target stays
# until that folder is cleaned (an export copies only the fragments of the components the game needs).
function(conjure_ship_third_party_notices target)
    get_property(noticesFile GLOBAL PROPERTY CONJURE_NOTICES_FILE)
    if(NOT noticesFile)
        message(FATAL_ERROR
            "conjure_ship_third_party_notices(${target}): conjure_write_third_party_notices() has not run")
    endif()
    # Executables land in bin (CMakeLists.txt) plus a per-configuration folder on multi-config generators; a
    # target-dependent expression is not allowed in OUTPUT.
    get_target_property(outputDirectory ${target} RUNTIME_OUTPUT_DIRECTORY)
    if(NOT outputDirectory)
        message(FATAL_ERROR "conjure_ship_third_party_notices(${target}): the target has no runtime output directory")
    endif()
    if(CONJURE_IS_MULTI_CONFIG)
        string(APPEND outputDirectory "/$<CONFIG>")
    endif()
    get_property(componentFiles GLOBAL PROPERTY CONJURE_NOTICES_COMPONENT_FILES)
    set(shippedFiles "")
    foreach(file IN ITEMS "${noticesFile}" ${componentFiles})
        cmake_path(GET file FILENAME fileName)
        set(shippedFile "${outputDirectory}/${fileName}")
        add_custom_command(
            OUTPUT "${shippedFile}"
            COMMAND "${CMAKE_COMMAND}" -E copy "${file}" "${shippedFile}"
            DEPENDS "${file}"
            COMMENT "notices: writing ${fileName} next to ${target}"
            VERBATIM
        )
        list(APPEND shippedFiles "${shippedFile}")
    endforeach()
    add_custom_target(${target}_notices DEPENDS ${shippedFiles})
    set_target_properties(${target}_notices PROPERTIES FOLDER "Engine")
    add_dependencies(${target} ${target}_notices)
endfunction()

# Writes the throwaway project of one probe case, a project without a language that includes
# cmake/ConjureNoticesProbe.cmake, into a folder of its own (the cases run side by side and write their fixtures
# next to it) and sets <outVariable> to that folder.
function(_conjure_notice_probe_root outVariable case)
    set(root "${PROJECT_BINARY_DIR}/notices_probe/${case}")
    file(WRITE "${root}/source/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.28)
project(conjure_notices_probe VERSION 1.2.3 LANGUAGES NONE)
include("${CONJURE_NOTICES_PROBE}")
]=])
    set(${outVariable} "${root}" PARENT_SCOPE)
endfunction()

# Registers one configure probe of this file as the CTest entry notices.<name>: the probe project is configured
# afresh on every run with PROBE_CASE=<case>, and the entry passes when the configure prints <pattern>. For a case
# that must stop the configure the pattern is the text of its FATAL_ERROR; CMake breaks such a text at spaces, so a
# pattern joins its words with ".*".
function(_conjure_notice_add_probe name case pattern)
    _conjure_notice_probe_root(root "${case}")
    add_test(NAME notices.${name}
        COMMAND "${CMAKE_COMMAND}" --fresh -S "${root}/source" -B "${root}/build"
            -G "${CMAKE_GENERATOR}" "-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
            "-DCONJURE_NOTICES_PROBE=${PROJECT_SOURCE_DIR}/cmake/ConjureNoticesProbe.cmake" "-DPROBE_CASE=${case}"
    )
    set_tests_properties(notices.${name} PROPERTIES LABELS "build" TIMEOUT 120 PASS_REGULAR_EXPRESSION "${pattern}")
endfunction()

# Registers the CTest entries of the notices (call it from a directory below tests/, where testing is enabled):
#
#   notices.configure_*, notices.*_fails_configure   what conjure_write_third_party_notices() writes for a tree
#       with and without the editor, every registration this file refuses, and every declaration that
#       conjure_check_third_party_pins() accepts (in the configure_* entries) or refuses, and the NVRHI header tags
#       that conjure_check_nvrhi_header_pins() (third_party/nvrhi_checks.cmake) accepts or refuses
#       (cmake/ConjureNoticesProbe.cmake)
#   notices.ship_places_and_restores_the_file         conjure_ship_third_party_notices() through a real build of
#       the probe: the file appears, returns after it was deleted and follows a changed configure
#   notices.configure_component_tree, notices.ship_component_fragment_follows_its_registration
#                          a COMPONENT notice is left out of the runtime notices and written to its component's
#       fragment, which is shipped beside them, rewritten when the registration changes and removed with it
#   notices.up_to_date     the tracked THIRD_PARTY_NOTICES.md against the licence files this tree fetched (a
#       section of software the tree does not fetch is compared by the notice it was written for, not its text)
#   notices.tool           the self-test of tools/third_party_notices.py
#
# The last two need a Python interpreter and are left out without one, as the tool entries of tests/CMakeLists.txt.
function(conjure_add_third_party_notices_tests)
    get_property(manifest GLOBAL PROPERTY CONJURE_NOTICES_MANIFEST)
    if(NOT manifest OR TEST notices.configure_runtime_tree)
        return()
    endif()

    _conjure_notice_add_probe(configure_runtime_tree runtime_tree "notices probe: runtime_tree passed")
    _conjure_notice_add_probe(configure_editor_tree editor_tree "notices probe: editor_tree passed")
    _conjure_notice_add_probe(pin_mismatch_fails_configure pin_mismatch
        "VERSION.*'v2[.]0'.*is.*not.*the.*tag.*'v1[.]0'.*declares.*for.*probe_dependency")
    _conjure_notice_add_probe(archive_mismatch_fails_configure archive_mismatch
        "VERSION.*'v9'.*is.*not.*the.*archive.*'9999999999999999999999999999999999999999'.*declares.*for.*probe_absent")
    _conjure_notice_add_probe(regression_f772_git_pin_fails_configure pins_git
        "declares.*probe_git.*without.*pinning.*it.*to.*a.*hashed.*archive:.*downloads.*with.*GIT_REPOSITORY")
    _conjure_notice_add_probe(pins_git_option_beside_hash_fails_configure pins_git_beside_hash
        "declares.*probe_mixed.*without.*pinning.*it.*downloads.*with.*GIT_SHALLOW")
    _conjure_notice_add_probe(pins_download_command_fails_configure pins_download_command
        "declares.*probe_command.*without.*pinning.*it.*downloads.*with.*DOWNLOAD_COMMAND")
    _conjure_notice_add_probe(pins_declaration_without_url_fails_configure pins_no_url
        "declares.*probe_no_url.*without.*pinning.*it.*names.*no.*URL[.]")
    _conjure_notice_add_probe(pins_declaration_without_hash_fails_configure pins_no_hash
        "declares.*probe_unhashed.*without.*pinning.*it.*names.*no.*URL_HASH.*SHA256=<64.*hex.*digits>")
    _conjure_notice_add_probe(pins_md5_hash_fails_configure pins_md5_hash
        "declares.*probe_md5.*without.*pinning.*it.*names.*no.*URL_HASH.*SHA256=<64.*hex.*digits>")
    _conjure_notice_add_probe(pins_short_hash_fails_configure pins_short_hash
        "declares.*probe_short.*without.*pinning.*it.*names.*no.*URL_HASH.*SHA256=<64.*hex.*digits>")
    _conjure_notice_add_probe(pins_lower_case_declaration_fails_configure pins_lower_case
        "declares.*probe_lower.*without.*pinning.*it.*downloads.*with.*GIT_REPOSITORY")
    _conjure_notice_add_probe(pins_direct_populate_fails_configure pins_populate
        "fetches.*probe_populate.*with.*the.*direct.*form.*of.*FetchContent_Populate,.*which.*neither")
    _conjure_notice_add_probe(pins_external_project_fails_configure pins_external_project
        "fetches.*probe_external.*with.*ExternalProject_Add,.*which.*neither")
    _conjure_notice_add_probe(pins_quoted_keyword_fails_configure pins_quoted_keyword
        "declares.*probe_quoted.*without.*pinning.*it.*downloads.*with.*GIT_REPOSITORY")
    _conjure_notice_add_probe(pins_option_after_bracket_comment_fails_configure pins_bracket_comment
        "declares.*probe_bracket.*without.*pinning.*it.*downloads.*with.*GIT_REPOSITORY")
    _conjure_notice_add_probe(pins_bracket_in_line_comment_hides_nothing_fails_configure pins_bracket_in_line_comment
        "declares.*probe_after.*without.*pinning.*it.*downloads.*with.*GIT_REPOSITORY")
    _conjure_notice_add_probe(pins_cmake_language_fails_configure pins_cmake_language
        "cmake_language.cmake.*calls.*cmake_language\\(\\),.*which.*can.*run.*a.*download.*command")
    _conjure_notice_add_probe(pins_nvrhi_header_tag_differs_fails_configure pins_nvrhi_differing
        "NVRHI.*asks.*for.*the.*vulkan.*headers.*at.*v1[.]4[.]353,.*and.*vulkan_headers.*is.*pinned.*at.*v1[.]4[.]352")
    _conjure_notice_add_probe(pins_nvrhi_header_tag_unset_fails_configure pins_nvrhi_unset
        "NVRHI.*no.*longer.*sets.*NVRHI_DIRECTX_HEADERS_GIT_TAG")
    _conjure_notice_add_probe(pins_nvrhi_unknown_dependency_fails_configure pins_nvrhi_unknown_dependency
        "NVRHI.*declares.*the.*dependency.*nvapi,.*which.*it.*would.*fetch.*from.*git")
    _conjure_notice_add_probe(pins_nvrhi_rtxmu_enabled_fails_configure pins_nvrhi_rtxmu_enabled
        "NVRHI_WITH_RTXMU.*is.*on,.*so.*the.*pinned.*NVRHI.*fetches.*rtxmu")
    _conjure_notice_add_probe(pins_nvrhi_missing_file_fails_configure pins_nvrhi_missing_file
        "third_party:.*'.*nvrhi/not_there/CMakeLists[.]txt'.*is.*not.*NVRHI's.*CMakeLists[.]txt")
    _conjure_notice_add_probe(pins_missing_file_fails_configure pins_missing_file
        "conjure_check_third_party_pins:.*'.*not_there[.]cmake'.*is.*not.*a.*file")
    _conjure_notice_add_probe(pins_without_files_fail_configure pins_no_files
        "conjure_check_third_party_pins:.*name.*the.*files.*that.*declare.*dependencies")
    _conjure_notice_add_probe(missing_licence_file_fails_configure missing_licence_file
        "licence.*file.*dependency/COPYING'.*of.*Alpha.*does.*not.*exist")
    _conjure_notice_add_probe(notice_registered_twice_fails_configure registered_twice
        "notice\\(alpha\\):.*registered.*twice")
    _conjure_notice_add_probe(unknown_scope_fails_configure unknown_scope
        "SCOPE.*is.*RUNTIME,.*EDITOR.*or.*BUILD,.*not.*'SERVER'")
    _conjure_notice_add_probe(notice_without_terms_fails_configure no_terms
        "without.*LICENSE_FILES.*needs.*a.*NOTE")
    _conjure_notice_add_probe(host_files_without_flag_fail_configure host_files_without_flag
        "HOST_FILES.*and.*HOST_VERSION.*need.*HOST_PROVIDED")
    _conjure_notice_add_probe(host_provided_with_pin_fails_configure host_provided_with_pin
        "HOST_PROVIDED.*software.*is.*not.*pinned")
    _conjure_notice_add_probe(line_break_in_text_fails_configure line_break_in_text
        "NOTE.*must.*not.*hold.*a.*line.*break")
    _conjure_notice_add_probe(second_write_fails_configure written_twice
        "conjure_write_third_party_notices:.*called.*twice")
    _conjure_notice_add_probe(ship_before_write_fails_configure ship_before_write
        "conjure_write_third_party_notices\\(\\).*has.*not.*run")
    _conjure_notice_add_probe(declaration_without_notice_fails_configure declaration_without_notice
        "declares.*the.*dependency.*probe_absent.*and.*no.*conjure_third_party_notice\\(\\).*names.*it")
    _conjure_notice_add_probe(configure_component_tree component_tree "notices probe: component_tree passed")
    _conjure_notice_add_probe(component_with_editor_scope_fails_configure component_editor
        "COMPONENT.*names.*a.*runtime.*component,.*so.*it.*needs.*SCOPE.*RUNTIME,.*not.*'EDITOR'")
    _conjure_notice_add_probe(component_with_build_scope_fails_configure component_build
        "COMPONENT.*names.*a.*runtime.*component,.*so.*it.*needs.*SCOPE.*RUNTIME,.*not.*'BUILD'")

    # The "ship" case is configured and built by the probe itself, in script mode.
    _conjure_notice_probe_root(shipRoot ship)
    add_test(NAME notices.ship_places_and_restores_the_file
        COMMAND "${CMAKE_COMMAND}" "-DPROBE_SOURCE=${shipRoot}/source" "-DPROBE_BINARY=${shipRoot}/build"
            "-DPROBE_GENERATOR=${CMAKE_GENERATOR}" "-DPROBE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
            -P "${PROJECT_SOURCE_DIR}/cmake/ConjureNoticesProbe.cmake"
    )
    set_tests_properties(notices.ship_places_and_restores_the_file PROPERTIES
        LABELS "build" TIMEOUT 300 PASS_REGULAR_EXPRESSION "notices probe: ship passed"
    )
    _conjure_notice_probe_root(shipComponentRoot ship_component)
    add_test(NAME notices.ship_component_fragment_follows_its_registration
        COMMAND "${CMAKE_COMMAND}" "-DPROBE_SOURCE=${shipComponentRoot}/source"
            "-DPROBE_BINARY=${shipComponentRoot}/build" "-DPROBE_GENERATOR=${CMAKE_GENERATOR}"
            "-DPROBE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}" -DPROBE_SCRIPT_CASE=ship_component
            -P "${PROJECT_SOURCE_DIR}/cmake/ConjureNoticesProbe.cmake"
    )
    set_tests_properties(notices.ship_component_fragment_follows_its_registration PROPERTIES
        LABELS "build" TIMEOUT 300 PASS_REGULAR_EXPRESSION "notices probe: ship_component passed"
    )

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(NOT Python3_Interpreter_FOUND)
        message(STATUS "third-party notices: Python 3 not found, notices.up_to_date and notices.tool not registered")
        return()
    endif()
    add_test(NAME notices.up_to_date
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/third_party_notices.py"
                --check --manifest "${manifest}"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(notices.up_to_date PROPERTIES LABELS "generated" TIMEOUT 120)
    add_test(NAME notices.tool
        COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/tests/test_third_party_notices.py"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    )
    set_tests_properties(notices.tool PROPERTIES LABELS "generated" TIMEOUT 120)
endfunction()
