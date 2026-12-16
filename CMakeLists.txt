cmake_minimum_required(VERSION 3.25)
project(gittools LANGUAGES C CXX)

if(NOT WIN32 AND NOT (UNIX AND NOT APPLE))
    message(FATAL_ERROR "gittools targets Windows and Linux.")
endif()

if(WIN32)
    enable_language(RC)
endif()

set(GITTOOLS_VERSION "0.4" CACHE STRING "Version to stamp into the binary, e.g. 1.2.3 or v1.2.3-rc1")

string(REGEX REPLACE "^[vV]" "" GITTOOLS_VERSION_STR "${GITTOOLS_VERSION}")
string(REGEX MATCH "^[0-9]+(\\.[0-9]+)*" GITTOOLS_VERSION_NUMERIC
       "${GITTOOLS_VERSION_STR}")
if(NOT GITTOOLS_VERSION_NUMERIC)
    message(FATAL_ERROR
        "GITTOOLS_VERSION '${GITTOOLS_VERSION}' must look like 1.2.3 or v1.2.3")
endif()
string(REPLACE "." ";" GITTOOLS_VERSION_PARTS "${GITTOOLS_VERSION_NUMERIC}")
list(LENGTH GITTOOLS_VERSION_PARTS GITTOOLS_VERSION_COUNT)
if(GITTOOLS_VERSION_COUNT GREATER 4)
    message(FATAL_ERROR
        "GITTOOLS_VERSION '${GITTOOLS_VERSION}' has more than four numbers")
endif()
while(GITTOOLS_VERSION_COUNT LESS 4)
    list(APPEND GITTOOLS_VERSION_PARTS 0)
    math(EXPR GITTOOLS_VERSION_COUNT "${GITTOOLS_VERSION_COUNT} + 1")
endwhile()
foreach(part IN LISTS GITTOOLS_VERSION_PARTS)
    if(part GREATER 65535)
        message(FATAL_ERROR
            "GITTOOLS_VERSION '${GITTOOLS_VERSION}': each number must be <= 65535")
    endif()
endforeach()
list(JOIN GITTOOLS_VERSION_PARTS "," GITTOOLS_VERSION_FIELDS)
list(JOIN GITTOOLS_VERSION_PARTS "." GITTOOLS_VERSION_FULL)
message(STATUS "gittools: version ${GITTOOLS_VERSION_STR} (${GITTOOLS_VERSION_FULL})")

set(GITTOOLS_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(GITTOOLS_RESOURCE_DIR  "${CMAKE_CURRENT_SOURCE_DIR}/resources")
configure_file(src/Version.h.in "${GITTOOLS_GENERATED_DIR}/Version.h" @ONLY)
if(WIN32)
    configure_file(resources/app.manifest.in "${GITTOOLS_GENERATED_DIR}/app.manifest" @ONLY)
    configure_file(resources/app.rc.in "${GITTOOLS_GENERATED_DIR}/app.rc" @ONLY)
endif()

set(GITTOOLS_SOUNDS LineInserted:diffLineInserted LineDeleted:diffLineDeleted)
set(GITTOOLS_SOUND_FILES "")
foreach(sound IN LISTS GITTOOLS_SOUNDS)
    string(REGEX REPLACE "^[^:]*:" "" sound_file "${sound}")
    list(APPEND GITTOOLS_SOUND_FILES "${GITTOOLS_RESOURCE_DIR}/${sound_file}.flac")
endforeach()
string(REPLACE ";" "," GITTOOLS_SOUNDS_ARG "${GITTOOLS_SOUNDS}")
add_custom_command(
    OUTPUT "${GITTOOLS_GENERATED_DIR}/Sounds.cpp"
    COMMAND "${CMAKE_COMMAND}"
        "-DSOUNDS=${GITTOOLS_SOUNDS_ARG}"
        "-DRESOURCE_DIR=${GITTOOLS_RESOURCE_DIR}"
        "-DTEMPLATE=${CMAKE_CURRENT_SOURCE_DIR}/src/audio/Sounds.cpp.in"
        "-DOUTPUT=${GITTOOLS_GENERATED_DIR}/Sounds.cpp"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedSounds.cmake"
    DEPENDS
        ${GITTOOLS_SOUND_FILES}
        src/audio/Sounds.cpp.in
        cmake/EmbedSounds.cmake
    VERBATIM
)

set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(GITTOOLS_LTO "Link-time optimisation in optimised builds" ON)
option(GITTOOLS_EXCEPTIONS "Build with C++ exceptions enabled" OFF)
option(GITTOOLS_STATIC_CRT "Statically link the MSVC C runtime" ON)
option(GITTOOLS_HYBRID_CRT "With the static CRT, use the Windows 10+ system UCRT" ON)
option(GITTOOLS_VFE "Drop unused virtual functions with clang LTO" ON)
option(GITTOOLS_LINK_MAP "Write gittools.map next to the executable" OFF)
option(GITTOOLS_APP "Build the gittools application (needs wxWidgets)" ON)
option(GITTOOLS_TESTS "Build the unit tests" OFF)
option(GITTOOLS_FORGE "GitHub, Gitea and Redmine integration (needs libcurl on Linux)" ON)
option(GITTOOLS_WERROR "Treat compiler warnings in gittools code as errors" OFF)
set(GITTOOLS_SANITIZE "" CACHE STRING "Sanitizers for GCC/Clang builds, e.g. address,undefined")
if(GITTOOLS_STATIC_CRT)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(GITTOOLS_CLANG_CL TRUE)
else()
    set(GITTOOLS_CLANG_CL FALSE)
endif()

set(GITTOOLS_CXX "$<COMPILE_LANGUAGE:CXX>")
set(GITTOOLS_OPT_LINK "$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>")
set(GITTOOLS_OPT "$<AND:$<COMPILE_LANGUAGE:C,CXX>,${GITTOOLS_OPT_LINK}>")
set(GITTOOLS_OPT_CXX "$<AND:$<COMPILE_LANGUAGE:CXX>,${GITTOOLS_OPT_LINK}>")

function(gittools_find_llvm_tools result)
    get_filename_component(dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    string(REGEX MATCH "^[0-9]+" major "${CMAKE_CXX_COMPILER_VERSION}")
    set(found TRUE)
    foreach(tool IN LISTS ARGN)
        string(MAKE_C_IDENTIFIER "${tool}" id)
        string(TOUPPER "GITTOOLS_${id}" var)
        find_program(${var} NAMES "${tool}" "${tool}-${major}" HINTS "${dir}")
        if(NOT ${var})
            set(found FALSE)
        endif()
    endforeach()
    set(${result} ${found} PARENT_SCOPE)
endfunction()

function(gittools_enable_clang_lto clang_prefix)
    add_compile_options("$<${GITTOOLS_OPT}:-flto>")
    if(GITTOOLS_VFE)
        add_compile_options(
            "$<${GITTOOLS_OPT_CXX}:${clang_prefix}-fwhole-program-vtables>"
            "$<${GITTOOLS_OPT_CXX}:${clang_prefix}-fvirtual-function-elimination>"
        )
    endif()
endfunction()

if(MSVC)
    add_compile_options(
        "$<${GITTOOLS_CXX}:/utf-8>"
        "$<${GITTOOLS_CXX}:/GR->"
    )

    if(NOT GITTOOLS_CLANG_CL)
        add_compile_options(
            "$<${GITTOOLS_CXX}:/permissive->"
            "$<${GITTOOLS_CXX}:/Zc:__cplusplus>"
        )
    endif()

    add_compile_definitions(_USE_STD_VECTOR_ALGORITHMS=0 _HAS_STATIC_RTTI=0)

    if(NOT GITTOOLS_EXCEPTIONS)
        string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
        add_compile_options("$<${GITTOOLS_CXX}:/EHs-c->")
        add_compile_definitions(_HAS_EXCEPTIONS=0)
    endif()

    string(REPLACE "/O2" "/Os"
        CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
    string(REPLACE "/O2" "/Os"
        CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE}")

    add_compile_options(
        "$<${GITTOOLS_OPT}:/Gy>"
        "$<${GITTOOLS_OPT}:/Gw>"
    )
    add_link_options(
        "$<${GITTOOLS_OPT_LINK}:/OPT:REF>"
        "$<${GITTOOLS_OPT_LINK}:/OPT:ICF>"
        "$<${GITTOOLS_OPT_LINK}:/INCREMENTAL:NO>"
    )

    if(GITTOOLS_STATIC_CRT AND GITTOOLS_HYBRID_CRT)
        set(GITTOOLS_UCRT "ucrt$<$<CONFIG:Debug>:d>.lib")
        add_link_options("/NODEFAULTLIB:lib${GITTOOLS_UCRT}"
                         "/DEFAULTLIB:${GITTOOLS_UCRT}")
    endif()

    if(GITTOOLS_CLANG_CL)
        add_compile_options("$<${GITTOOLS_OPT}:/clang:-Oz>")
    endif()

    if(GITTOOLS_LTO AND NOT GITTOOLS_CLANG_CL)
        add_compile_options("$<${GITTOOLS_OPT}:/GL>")
        add_link_options("$<${GITTOOLS_OPT_LINK}:/LTCG>")
    elseif(GITTOOLS_LTO AND GITTOOLS_CLANG_CL)
        gittools_find_llvm_tools(GITTOOLS_LLVM_FOUND lld-link llvm-lib)
        if(GITTOOLS_LLVM_FOUND)
            set(CMAKE_LINKER "${GITTOOLS_LLD_LINK}")
            set(CMAKE_AR "${GITTOOLS_LLVM_LIB}")
            gittools_enable_clang_lto("/clang:")
            message(STATUS "gittools: LTO via ${GITTOOLS_LLD_LINK}")
        else()
            message(STATUS "gittools: lld-link or llvm-lib not found, LTO off")
        endif()
    endif()
else()
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        set(GITTOOLS_CLANG TRUE)
        set(GITTOOLS_SIZE_FLAG "-Oz")
    else()
        set(GITTOOLS_CLANG FALSE)
        set(GITTOOLS_SIZE_FLAG "-Os")
    endif()
    foreach(lang C CXX)
        string(REPLACE "-O3" "${GITTOOLS_SIZE_FLAG}"
            CMAKE_${lang}_FLAGS_RELEASE "${CMAKE_${lang}_FLAGS_RELEASE}")
    endforeach()

    add_compile_options("$<${GITTOOLS_CXX}:-fno-rtti>")
    if(NOT GITTOOLS_EXCEPTIONS)
        add_compile_options(
            "$<${GITTOOLS_CXX}:-fno-exceptions>"
            "$<${GITTOOLS_OPT}:-fno-unwind-tables>"
            "$<${GITTOOLS_OPT}:-fno-asynchronous-unwind-tables>"
        )
    endif()

    add_compile_options(
        "$<${GITTOOLS_OPT}:-ffunction-sections>"
        "$<${GITTOOLS_OPT}:-fdata-sections>"
    )
    add_link_options(
        "-Wl,--as-needed"
        "$<${GITTOOLS_OPT_LINK}:-Wl,--gc-sections>"
        "$<${GITTOOLS_OPT_LINK}:-s>"
    )

    include(CheckLinkerFlag)
    check_linker_flag(CXX "-Wl,-z,pack-relative-relocs" GITTOOLS_HAS_RELR)
    if(GITTOOLS_HAS_RELR)
        add_link_options("-Wl,-z,pack-relative-relocs")
    endif()

    if(GITTOOLS_LTO AND GITTOOLS_CLANG)
        gittools_find_llvm_tools(GITTOOLS_LLVM_FOUND ld.lld llvm-ar llvm-ranlib)
        if(GITTOOLS_LLVM_FOUND)
            set(CMAKE_AR "${GITTOOLS_LLVM_AR}")
            set(CMAKE_RANLIB "${GITTOOLS_LLVM_RANLIB}")
            gittools_enable_clang_lto("")
            add_link_options(
                "--ld-path=${GITTOOLS_LD_LLD}"
                "$<${GITTOOLS_OPT_LINK}:-flto>"
                "$<${GITTOOLS_OPT_LINK}:-Wl,--icf=all>"
            )
            message(STATUS "gittools: LTO via ${GITTOOLS_LD_LLD}")
        else()
            message(STATUS "gittools: lld or llvm-ar not found, LTO off")
        endif()
    elseif(GITTOOLS_LTO)
        include(CheckIPOSupported)
        check_ipo_supported(RESULT GITTOOLS_IPO LANGUAGES C CXX)
        if(GITTOOLS_IPO)
            set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
            set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL ON)
            message(STATUS "gittools: LTO on")
        else()
            message(STATUS "gittools: LTO not supported by this toolchain, off")
        endif()
    endif()
endif()

if(GITTOOLS_SANITIZE)
    if(MSVC)
        message(FATAL_ERROR "GITTOOLS_SANITIZE needs GCC or Clang")
    endif()
    add_compile_options(
        "-fsanitize=${GITTOOLS_SANITIZE}"
        -fno-sanitize-recover=all
        -fno-omit-frame-pointer
    )
    add_link_options("-fsanitize=${GITTOOLS_SANITIZE}")
    message(STATUS "gittools: sanitizers ${GITTOOLS_SANITIZE}")
endif()

function(gittools_configure_target target)
    set_target_properties(${target} PROPERTIES CXX_STANDARD 23)
    target_include_directories(${target} PRIVATE
        "${PROJECT_SOURCE_DIR}/src"
        "${GITTOOLS_GENERATED_DIR}"
    )
    if(WIN32)
        target_compile_definitions(${target} PRIVATE
            UNICODE
            _UNICODE
            NOMINMAX
            WIN32_LEAN_AND_MEAN
        )
    endif()
    if(MSVC)
        target_compile_options(${target} PRIVATE
            "$<${GITTOOLS_CXX}:/W4>"
            "$<$<BOOL:${GITTOOLS_WERROR}>:/WX>"
        )
    else()
        target_compile_options(${target} PRIVATE
            -Wall
            -Wextra
            -Wshadow
            "$<$<BOOL:${GITTOOLS_WERROR}>:-Werror>"
            -fvisibility=hidden
            -fvisibility-inlines-hidden
        )
    endif()
endfunction()

if(WIN32)
    set(GITTOOLS_PLATFORM_DIR src/platform/win)
else()
    set(GITTOOLS_PLATFORM_DIR src/platform/posix)
endif()

add_library(gittools_core OBJECT
    src/git/CommitStore.cpp
    src/git/Compression.cpp
    src/git/Config.cpp
    src/git/Diff.cpp
    src/git/EditorFile.cpp
    src/git/Git.cpp
    src/git/Parsers.cpp
    src/git/Rebase.cpp
    src/git/Transcript.cpp
    src/git/WorkTree.cpp
    src/forge/Remote.cpp
    ${GITTOOLS_PLATFORM_DIR}/Compression.cpp
    ${GITTOOLS_PLATFORM_DIR}/Encoding.cpp
    ${GITTOOLS_PLATFORM_DIR}/Process.cpp
    ${GITTOOLS_PLATFORM_DIR}/System.cpp
)
gittools_configure_target(gittools_core)
if(WIN32)
    target_link_libraries(gittools_core PUBLIC user32 cabinet)
else()
    find_package(ZLIB REQUIRED)
    find_package(Threads REQUIRED)
    target_link_libraries(gittools_core PUBLIC ZLIB::ZLIB Threads::Threads)
endif()

include(FetchContent)

if(GITTOOLS_FORGE)
    FetchContent_Declare(
        nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
        URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR do-not-add-subdirectory
    )
    FetchContent_MakeAvailable(nlohmann_json)
    target_sources(gittools_core PRIVATE
        src/forge/Auth.cpp
        src/forge/Checks.cpp
        src/forge/Dates.cpp
        src/forge/Forge.cpp
        src/forge/ForgeTracker.cpp
        src/forge/Http.cpp
        src/forge/Issues.cpp
        src/forge/Json.cpp
        src/forge/Markdown.cpp
        src/forge/PullRequests.cpp
        src/forge/PushNotes.cpp
        src/forge/Redmine.cpp
        src/forge/Reviews.cpp
        src/forge/Tracker.cpp
        ${GITTOOLS_PLATFORM_DIR}/Http.cpp
    )
    target_include_directories(gittools_core SYSTEM PUBLIC
        "${nlohmann_json_SOURCE_DIR}/include")
    target_compile_definitions(gittools_core PUBLIC
        GITTOOLS_FORGE=1
        JSON_USE_IMPLICIT_CONVERSIONS=0
    )
    if(WIN32)
        target_link_libraries(gittools_core PUBLIC winhttp)
    else()
        find_package(CURL REQUIRED)
        target_link_libraries(gittools_core PUBLIC CURL::libcurl)
    endif()
endif()

if(GITTOOLS_TESTS)
    enable_testing()
    FetchContent_Declare(
        doctest
        URL https://github.com/doctest/doctest/archive/refs/tags/v2.4.12.tar.gz
        URL_HASH SHA256=73381c7aa4dee704bd935609668cf41880ea7f19fa0504a200e13b74999c2d70
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR do-not-add-subdirectory
    )
    FetchContent_MakeAvailable(doctest)
    add_subdirectory(tests)
endif()

if(NOT GITTOOLS_APP)
    return()
endif()

FetchContent_Declare(
    miniaudio
    URL https://github.com/mackron/miniaudio/archive/refs/tags/0.11.25.tar.gz
    URL_HASH SHA256=b900edcffe979816e2560a0580b9b1216d674b4f17fbadeca8f777a7f8ab0274
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR do-not-add-subdirectory
)
FetchContent_MakeAvailable(miniaudio)

set(GITTOOLS_WX_OFF
    wxBUILD_SHARED
    wxBUILD_INSTALL
    wxBUILD_LOCALES
    wxBUILD_SAMPLES
    wxBUILD_TESTS
    wxBUILD_DEMOS
    wxBUILD_BENCHMARKS
    wxUSE_ABOUTDLG
    wxUSE_ACCESSIBILITY
    wxUSE_ACTIVEX
    wxUSE_ACTIVITYINDICATOR
    wxUSE_ADDREMOVECTRL
    wxUSE_AFM_FOR_POSTSCRIPT
    wxUSE_ANIMATIONCTRL
    wxUSE_APPLE_IEEE
    wxUSE_ARCHIVE_STREAMS
    wxUSE_ARTPROVIDER_STD
    wxUSE_ARTPROVIDER_TANGO
    wxUSE_AUI
    wxUSE_BANNERWINDOW
    wxUSE_BASE64
    wxUSE_BITMAPCOMBOBOX
    wxUSE_BMPBUTTON
    wxUSE_BUSYINFO
    wxUSE_CARET
    wxUSE_CHECKLISTBOX
    wxUSE_CHOICEBOOK
    wxUSE_CHOICEDLG
    wxUSE_CMDLINE_PARSER
    wxUSE_COLLPANE
    wxUSE_COLOURDLG
    wxUSE_COLOURPICKERCTRL
    wxUSE_COMMANDLINKBUTTON
    wxUSE_CONFIG
    wxUSE_CONSTRAINTS
    wxUSE_CRASHREPORT
    wxUSE_CREDENTIALDLG
    wxUSE_DBGHELP
    wxUSE_DC_TRANSFORM_MATRIX
    wxUSE_DEBUGREPORT
    wxUSE_DIALUP_MANAGER
    wxUSE_DIRDLG
    wxUSE_DIRPICKERCTRL
    wxUSE_DOC_VIEW_ARCHITECTURE
    wxUSE_DRAGIMAGE
    wxUSE_DYNAMIC_LOADER
    wxUSE_EDITABLELISTBOX
    wxUSE_EXPAT
    wxUSE_FILE_HISTORY
    wxUSE_FILECTRL
    wxUSE_FILEDLG
    wxUSE_FILEPICKERCTRL
    wxUSE_FILESYSTEM
    wxUSE_FINDREPLDLG
    wxUSE_FONTDLG
    wxUSE_FONTENUM
    wxUSE_FONTMAP
    wxUSE_FONTPICKERCTRL
    wxUSE_FS_ARCHIVE
    wxUSE_FS_INET
    wxUSE_FS_ZIP
    wxUSE_FSVOLUME
    wxUSE_FSWATCHER
    wxUSE_GAUGE
    wxUSE_GIF
    wxUSE_GRID
    wxUSE_HELP
    wxUSE_HOTKEY
    wxUSE_HTML
    wxUSE_HYPERLINKCTRL
    wxUSE_ICO_CUR
    wxUSE_IFF
    wxUSE_INFOBAR
    wxUSE_INICONF
    wxUSE_INTL
    wxUSE_IPC
    wxUSE_IPV6
    wxUSE_JOYSTICK
    wxUSE_LIBJPEG
    wxUSE_LIBPNG
    wxUSE_LIBTIFF
    wxUSE_LIBWEBP
    wxUSE_LISTBOOK
    wxUSE_LOG_DIALOG
    wxUSE_LOGGUI
    wxUSE_LOGWINDOW
    wxUSE_MARKUP
    wxUSE_MDI
    wxUSE_MDI_ARCHITECTURE
    wxUSE_MEDIACTRL
    wxUSE_METAFILE
    wxUSE_MIMETYPE
    wxUSE_MINIFRAME
    wxUSE_MS_HTML_HELP
    wxUSE_NANOSVG
    wxUSE_NATIVE_PROGRESSDLG
    wxUSE_NOTEBOOK
    wxUSE_NOTIFICATION_MESSAGE
    wxUSE_NUMBERDLG
    wxUSE_ODCOMBOBOX
    wxUSE_ON_FATAL_EXCEPTION
    wxUSE_OPENGL
    wxUSE_OWNER_DRAWN
    wxUSE_PALETTE
    wxUSE_PCX
    wxUSE_PNM
    wxUSE_POPUPWIN
    wxUSE_POSTSCRIPT
    wxUSE_POSTSCRIPT_ARCHITECTURE_IN_MSW
    wxUSE_PREFERENCES_EDITOR
    wxUSE_PRINTF_POS_PARAMS
    wxUSE_PRINTING_ARCHITECTURE
    wxUSE_PRIVATE_FONTS
    wxUSE_PROGRESSDLG
    wxUSE_PROPGRID
    wxUSE_PROTOCOL
    wxUSE_PROTOCOL_FILE
    wxUSE_PROTOCOL_FTP
    wxUSE_PROTOCOL_HTTP
    wxUSE_RADIOBOX
    wxUSE_RADIOBTN
    wxUSE_REARRANGECTRL
    wxUSE_REGEX
    wxUSE_RIBBON
    wxUSE_RICHMSGDLG
    wxUSE_RICHTEXT
    wxUSE_RICHTOOLTIP
    wxUSE_SASH
    wxUSE_SCROLLBAR
    wxUSE_SEARCHCTRL
    wxUSE_SECRETSTORE
    wxUSE_SNGLINST_CHECKER
    wxUSE_SOCKETS
    wxUSE_SOUND
    wxUSE_SPELLCHECK
    wxUSE_SPLASH
    wxUSE_SPLINES
    wxUSE_SPLITTER
    wxUSE_STACKWALKER
    wxUSE_STARTUP_TIPS
    wxUSE_STATBMP
    wxUSE_STATBOX
    wxUSE_STATLINE
    wxUSE_STC
    wxUSE_STD_IOSTREAM
    wxUSE_STOPWATCH
    wxUSE_SVG
    wxUSE_TARSTREAM
    wxUSE_TASKBARBUTTON
    wxUSE_TASKBARICON
    wxUSE_TASKBARICON_BALLOONS
    wxUSE_TEXTDLG
    wxUSE_TGA
    wxUSE_TIMEPICKCTRL
    wxUSE_TIPWINDOW
    wxUSE_TOGGLEBTN
    wxUSE_TOOLBAR
    wxUSE_TOOLBAR_NATIVE
    wxUSE_TOOLBOOK
    wxUSE_TREEBOOK
    wxUSE_TREECTRL
    wxUSE_TREELISTCTRL
    wxUSE_UIACTIONSIMULATOR
    wxUSE_URL
    wxUSE_VALIDATORS
    wxUSE_WEBREQUEST
    wxUSE_WEBVIEW
    wxUSE_WIZARDDLG
    wxUSE_WXHTML_HELP
    wxUSE_XLOCALE
    wxUSE_XML
    wxUSE_XPM
    wxUSE_XRC
    wxUSE_ZIPSTREAM
    wxUSE_ZLIB
)
set(GITTOOLS_WX_ON
    wxUSE_CALENDARCTRL
    wxUSE_COMBOBOX
    wxUSE_COMBOCTRL
    wxUSE_DATEPICKCTRL
    wxUSE_DATETIME
    wxUSE_LISTBOX
    wxUSE_SPINBTN
    wxUSE_SPINCTRL
)
if(WIN32)
    list(APPEND GITTOOLS_WX_OFF
        wxUSE_ANY
        wxUSE_DATAVIEWCTRL
        wxUSE_DRAG_AND_DROP
        wxUSE_GRAPHICS_CONTEXT
        wxUSE_HEADERCTRL
        wxUSE_TEXTBUFFER
        wxUSE_TEXTFILE
    )
else()
    list(APPEND GITTOOLS_WX_ON
        wxUSE_DATAVIEWCTRL
        wxUSE_DRAG_AND_DROP
        wxUSE_HEADERCTRL
        wxUSE_NATIVE_DATAVIEWCTRL
    )
    list(APPEND GITTOOLS_WX_OFF
        wxUSE_GTKPRINT
        wxUSE_LIBMSPACK
        wxUSE_LIBNOTIFY
        wxUSE_LIBSDL
        wxUSE_XTEST
    )
endif()
foreach(wx_setting IN LISTS GITTOOLS_WX_OFF)
    set(${wx_setting} OFF CACHE BOOL gittools FORCE)
endforeach()
foreach(wx_setting IN LISTS GITTOOLS_WX_ON)
    set(${wx_setting} ON CACHE BOOL gittools FORCE)
endforeach()
set(wxBUILD_MONOLITHIC ON CACHE BOOL gittools FORCE)
set(wxBUILD_COMPATIBILITY NONE CACHE STRING gittools FORCE)
if(MSVC)
    set(wxBUILD_USE_STATIC_RUNTIME ${GITTOOLS_STATIC_CRT} CACHE BOOL gittools FORCE)
endif()
set(wxBUILD_DEBUG_LEVEL 0 CACHE STRING gittools FORCE)
set(wxUSE_EXCEPTIONS ${GITTOOLS_EXCEPTIONS} CACHE BOOL gittools FORCE)
set(wxUSE_NO_RTTI ON CACHE BOOL gittools FORCE)

FetchContent_Declare(
    wxWidgets
    URL https://github.com/wxWidgets/wxWidgets/releases/download/v3.4.0/wxWidgets-3.4.0.tar.bz2
    URL_HASH SHA256=e23668b201f7be4379db70006e307414657a1739300c3720f5915947533031f9
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM
)
set(CMAKE_CXX_STANDARD 14)
FetchContent_MakeAvailable(wxWidgets)

add_executable(gittools
    src/main.cpp
    src/audio/Audio.cpp
    src/audio/Tones.cpp
    src/cli/Alias.cpp
    src/cli/Branches.cpp
    src/cli/Commit.cpp
    src/cli/Detached.cpp
    src/cli/DiffView.cpp
    src/cli/Editor.cpp
    src/cli/Dispatch.cpp
    src/cli/Log.cpp
    src/cli/PullLog.cpp
    src/cli/Rebase.cpp
    src/ui/App.cpp
    src/ui/BackgroundTask.cpp
    src/ui/BranchWindow.cpp
    src/ui/ChangeList.cpp
    src/ui/Columns.cpp
    src/ui/ColumnsDialog.cpp
    src/ui/CommitWindow.cpp
    src/ui/ConflictWindow.cpp
    src/ui/FilterDialog.cpp
    src/ui/DiffListWindow.cpp
    src/ui/DiffWindow.cpp
    src/ui/FindDialog.cpp
    src/ui/FormDialog.cpp
    src/ui/ListView.cpp
    src/ui/MessageEditor.cpp
    src/ui/LogTopRows.cpp
    src/ui/LogWindow.cpp
    src/ui/LogWorkTree.cpp
    src/ui/MenuFrame.cpp
    src/ui/OptionsDialog.cpp
    src/ui/RebaseWindow.cpp
    src/ui/ToolFrame.cpp
    src/ui/Widgets.cpp
    src/ui/WorkTreeActions.cpp
    "${GITTOOLS_GENERATED_DIR}/Sounds.cpp"
)

target_sources(gittools PRIVATE
    ${GITTOOLS_PLATFORM_DIR}/Announce.cpp
    ${GITTOOLS_PLATFORM_DIR}/ListView.cpp
    ${GITTOOLS_PLATFORM_DIR}/Shell.cpp
)
if(WIN32)
    target_sources(gittools PRIVATE "${GITTOOLS_GENERATED_DIR}/app.rc")
endif()
if(MSVC AND GITTOOLS_STATIC_CRT AND NOT GITTOOLS_EXCEPTIONS)
    target_sources(gittools PRIVATE src/platform/win/StdHooks.cpp)
endif()
if(GITTOOLS_FORGE)
    target_sources(gittools PRIVATE
        src/cli/PullRequests.cpp
        src/cli/Checks.cpp
        src/cli/Issues.cpp
        src/ui/CheckCache.cpp
        src/ui/ChecksWindow.cpp
        src/ui/ForgeBrowse.cpp
        src/ui/ForgeForms.cpp
        src/ui/ForgeRefs.cpp
        src/ui/IssuePicker.cpp
        src/ui/IssueWindow.cpp
        src/ui/ForgeLogin.cpp
        src/ui/RedmineLogin.cpp
        src/ui/PullRequestWindow.cpp
        src/ui/PushNotesDialog.cpp
        src/ui/PullReview.cpp
    )
endif()

gittools_configure_target(gittools)
target_include_directories(gittools SYSTEM PRIVATE "${miniaudio_SOURCE_DIR}")

target_compile_definitions(gittools PRIVATE
    wxDEBUG_LEVEL=${wxBUILD_DEBUG_LEVEL}
)
target_link_libraries(gittools PRIVATE gittools_core wxWidgets::wxWidgets)

if(WIN32)
    target_link_libraries(gittools PRIVATE
        shell32
        advapi32
        ole32
        oleaut32
        uiautomationcore
    )
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(GTK3 REQUIRED IMPORTED_TARGET gtk+-3.0)
    target_link_libraries(gittools PRIVATE
        PkgConfig::GTK3
        ${CMAKE_DL_LIBS}
        m
    )
endif()

if(MSVC)
    target_link_options(gittools PRIVATE "/MANIFEST:NO")
    if(GITTOOLS_LINK_MAP)
        target_link_options(gittools PRIVATE "/MAP")
    endif()
elseif(GITTOOLS_LINK_MAP)
    target_link_options(gittools PRIVATE
        "-Wl,-Map=$<TARGET_FILE_DIR:gittools>/gittools.map")
endif()

set_target_properties(gittools PROPERTIES OUTPUT_NAME "gittools")
add_custom_command(TARGET gittools POST_BUILD
    COMMAND "${CMAKE_COMMAND}" "-DFILE=$<TARGET_FILE:gittools>"
        -P "${PROJECT_SOURCE_DIR}/cmake/ReportSize.cmake"
    VERBATIM
)
