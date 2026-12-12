cmake_minimum_required(VERSION 3.15)

foreach(_cfc_pol CMP0069 CMP0077 CMP0091 CMP0092 CMP0135 CMP0141)
    if(POLICY ${_cfc_pol})
        cmake_policy(SET ${_cfc_pol} NEW)
    endif()
endforeach()

if((CMAKE_SYSTEM_NAME STREQUAL "Windows" OR CMAKE_SYSTEM_NAME STREQUAL "DOS")
   AND CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    set(CMAKE_OSX_ARCHITECTURES "")
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
endif()

project(c_frontend_core VERSION 0.1.0 LANGUAGES C)

if(DEFINED PROJECT_IS_TOP_LEVEL)
    set(CFC_IS_TOP_LEVEL "${PROJECT_IS_TOP_LEVEL}")
elseif(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    set(CFC_IS_TOP_LEVEL TRUE)
else()
    set(CFC_IS_TOP_LEVEL FALSE)
endif()

set(CMAKE_C_STANDARD 90)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(EMSCRIPTEN)
    set(CMAKE_C_EXTENSIONS ON)
else()
    set(CMAKE_C_EXTENSIONS OFF)
endif()

if(MSVC AND CMAKE_HOST_UNIX)
    set(CMAKE_INCLUDE_SYSTEM_FLAG_C "-I")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /MANIFEST:NO /INCREMENTAL:NO")
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} /MANIFEST:NO /INCREMENTAL:NO")
    if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
        set(TRY_SYS_LIB OFF CACHE BOOL "Disable host system packages under Wine cross-compile" FORCE)
        set(CMAKE_DISABLE_FIND_PACKAGE_SQLite3 ON CACHE BOOL "" FORCE)
        set(CMAKE_DISABLE_FIND_PACKAGE_CURL ON CACHE BOOL "" FORCE)
        set(CMAKE_DISABLE_FIND_PACKAGE_ZLIB ON CACHE BOOL "" FORCE)
        set(CMAKE_DISABLE_FIND_PACKAGE_Brotli ON CACHE BOOL "" FORCE)
    endif()
endif()

# ==============================================================================
# Build Variant & Feature Options
# ==============================================================================
set(CFC_CRT_LINKAGE "Shared" CACHE STRING "CRT Linkage: Shared (/MD, /MDd) vs Static (/MT, /MTd)")
set_property(CACHE CFC_CRT_LINKAGE PROPERTY STRINGS "Shared" "Static")

set(CFC_CHARSET "UNICODE" CACHE STRING "Charset: UNICODE vs ANSI")
set_property(CACHE CFC_CHARSET PROPERTY STRINGS "UNICODE" "ANSI")

set(CFC_THREADING "Multi-threaded" CACHE STRING "Threading: Multi-threaded vs Single-threaded")
set_property(CACHE CFC_THREADING PROPERTY STRINGS "Multi-threaded" "Single-threaded")

option(CFC_LTO "Enable Link-Time Optimization (IPO/LTO)" OFF)
option(BUILD_SHARED_LIBS "Build shared libraries instead of static" OFF)

set(CFC_MSVC_RTC "OFF" CACHE STRING "MSVC Runtime Checks (/RTC1, /RTCs, /RTCu, or OFF)")
set_property(CACHE CFC_MSVC_RTC PROPERTY STRINGS "OFF" "/RTC1" "/RTCs" "/RTCu" "RTC1" "RTCs" "RTCu")

option(CFC_ENABLE_COVERAGE "Enable code coverage instrumentation (GCC/Clang)" OFF)
option(CFC_ENABLE_ASAN "Enable AddressSanitizer (GCC/Clang)" OFF)
option(CFC_ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer (GCC/Clang)" OFF)
option(CFC_INSTALL "Generate install and CMake package export rules" OFF)
option(C_FRONTEND_CORE_BUILD_TESTING "Build c-frontend-core test suite" ON)

# Modular subsystem toggles (all ON by default)
option(CFC_ENABLE_SIGNALS "Enable Reactive Signals & State Registry subsystem" ON)
option(CFC_ENABLE_ROUTER "Enable Router & Predictive Back subsystem" ON)
option(CFC_ENABLE_ROOM "Enable Room DB, DAO, Invalidation & Sync subsystem" ON)
option(CFC_ENABLE_DATA_SOURCE "Enable Reactive DataSource & Room Paging subsystem" ON)
option(CFC_ENABLE_FORMS "Enable Headless Reactive Forms, CVA & Wizard subsystem" ON)
option(CFC_ENABLE_PREFERENCES "Enable Cross-Platform Preferences & Encrypted Store subsystem" ON)
option(CFC_ENABLE_I18N "Enable Internationalization (I18n) & Formatters subsystem" ON)

# Consume optional c-ci matrix cache variables cleanly
set(_cfc_effective_crt "${CFC_CRT_LINKAGE}")
if(DEFINED CDD_CRT_LINKAGE AND NOT CDD_CRT_LINKAGE STREQUAL "")
    set(_cfc_effective_crt "${CDD_CRT_LINKAGE}")
elseif(MSVC AND DEFINED CMAKE_MSVC_RUNTIME_LIBRARY AND NOT CMAKE_MSVC_RUNTIME_LIBRARY STREQUAL "")
    if(CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "DLL")
        set(_cfc_effective_crt "Shared")
    else()
        set(_cfc_effective_crt "Static")
    endif()
endif()
string(TOUPPER "${_cfc_effective_crt}" _CFC_CRT_UPPER)

set(_cfc_effective_charset "${CFC_CHARSET}")
if(DEFINED CDD_CHARSET AND NOT CDD_CHARSET STREQUAL "")
    set(_cfc_effective_charset "${CDD_CHARSET}")
endif()
string(TOUPPER "${_cfc_effective_charset}" _CFC_CHARSET_UPPER)

set(_cfc_effective_threading "${CFC_THREADING}")
if(DEFINED CDD_THREADING AND NOT CDD_THREADING STREQUAL "")
    set(_cfc_effective_threading "${CDD_THREADING}")
endif()
string(TOUPPER "${_cfc_effective_threading}" _CFC_THREADING_UPPER)

set(_cfc_effective_rtc "${CFC_MSVC_RTC}")
if(DEFINED CDD_MSVC_RTC AND NOT CDD_MSVC_RTC STREQUAL "")
    set(_cfc_effective_rtc "${CDD_MSVC_RTC}")
endif()

# Strip any incoming global coverage flags so subprojects are not instrumented
if("${CMAKE_C_FLAGS};${CMAKE_C_FLAGS_DEBUG}" MATCHES "(--coverage|-fprofile-arcs|-ftest-coverage)")
    set(CFC_ENABLE_COVERAGE ON)
endif()
foreach(_cov_var
    CMAKE_C_FLAGS CMAKE_C_FLAGS_DEBUG CMAKE_C_FLAGS_RELEASE
    CMAKE_C_FLAGS_RELWITHDEBINFO CMAKE_C_FLAGS_MINSIZEREL
    CMAKE_EXE_LINKER_FLAGS CMAKE_EXE_LINKER_FLAGS_DEBUG
    CMAKE_SHARED_LINKER_FLAGS CMAKE_SHARED_LINKER_FLAGS_DEBUG)
    if(DEFINED ${_cov_var})
        string(REPLACE "--coverage" "" ${_cov_var} "${${_cov_var}}")
        string(REPLACE "-fprofile-arcs" "" ${_cov_var} "${${_cov_var}}")
        string(REPLACE "-ftest-coverage" "" ${_cov_var} "${${_cov_var}}")
    endif()
endforeach()

# ==============================================================================
# Compiler, CRT, RTC, Threading & LTO Normalization
# ==============================================================================
set(_CFC_IS_MSVC_FRONTEND FALSE)
set(_CFC_IS_GNU_FRONTEND FALSE)
if(MSVC AND NOT CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
    set(_CFC_IS_MSVC_FRONTEND TRUE)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang" OR CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
    set(_CFC_IS_GNU_FRONTEND TRUE)
endif()

set(_CFC_MSVC_RUNTIME_LIBRARY "")
set(_CFC_RTC_FLAG "")
if(_CFC_IS_MSVC_FRONTEND)
    if(_CFC_CRT_UPPER STREQUAL "STATIC" OR _CFC_CRT_UPPER STREQUAL "MT")
        if(DEFINED CMAKE_MSVC_RUNTIME_LIBRARY AND CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "^MultiThreaded(Debug)?$")
            set(_CFC_MSVC_RUNTIME_LIBRARY "${CMAKE_MSVC_RUNTIME_LIBRARY}")
        else()
            set(_CFC_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        endif()
        set(C_ORM_CRT_LINKAGE "static" CACHE STRING "" FORCE)
        set(C_ABSTRACT_HTTP_CRT_LINKAGE "Static" CACHE STRING "" FORCE)
        set(C_ABSTRACT_HTTP_STATIC_CRT ON CACHE BOOL "" FORCE)
        set(CFS_CRT_LINKAGE "Static" CACHE STRING "" FORCE)
        set(C_CDD_STATIC_CRT ON CACHE BOOL "" FORCE)
        set(C_CDD_CRT_LINKAGE "Static" CACHE STRING "" FORCE)
        set(C89STRINGUTILS_CRT_LINKAGE "Static" CACHE STRING "" FORCE)
        set(C_STR_SPAN_CRT_LINKAGE "Static" CACHE STRING "" FORCE)
        set(GREATEST_USE_STATIC_CRT ON CACHE BOOL "" FORCE)
    else()
        if(DEFINED CMAKE_MSVC_RUNTIME_LIBRARY AND CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "^MultiThreaded(Debug)?DLL$")
            set(_CFC_MSVC_RUNTIME_LIBRARY "${CMAKE_MSVC_RUNTIME_LIBRARY}")
        else()
            set(_CFC_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
        endif()
        set(C_ORM_CRT_LINKAGE "dynamic" CACHE STRING "" FORCE)
        set(C_ABSTRACT_HTTP_CRT_LINKAGE "Shared" CACHE STRING "" FORCE)
        set(C_ABSTRACT_HTTP_STATIC_CRT OFF CACHE BOOL "" FORCE)
        set(CFS_CRT_LINKAGE "Shared" CACHE STRING "" FORCE)
        set(C_CDD_STATIC_CRT OFF CACHE BOOL "" FORCE)
        set(C_CDD_CRT_LINKAGE "Shared" CACHE STRING "" FORCE)
        set(C89STRINGUTILS_CRT_LINKAGE "Shared" CACHE STRING "" FORCE)
        set(C_STR_SPAN_CRT_LINKAGE "Shared" CACHE STRING "" FORCE)
        set(GREATEST_USE_STATIC_CRT OFF CACHE BOOL "" FORCE)
    endif()
    set(CMAKE_MSVC_RUNTIME_LIBRARY "${_CFC_MSVC_RUNTIME_LIBRARY}")

    if(CMAKE_HOST_UNIX AND POLICY CMP0141)
        if(NOT DEFINED CMAKE_MSVC_DEBUG_INFORMATION_FORMAT OR CMAKE_MSVC_DEBUG_INFORMATION_FORMAT STREQUAL "")
            set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "Embedded")
        endif()
    endif()

    if(NOT _cfc_effective_rtc STREQUAL "" AND NOT _cfc_effective_rtc STREQUAL "OFF")
        string(REGEX REPLACE "^/" "" _cfc_rtc_clean "${_cfc_effective_rtc}")
        if(_cfc_rtc_clean MATCHES "^(1|s|u)$")
            set(_CFC_RTC_FLAG "/RTC${_cfc_rtc_clean}")
        else()
            set(_CFC_RTC_FLAG "/${_cfc_rtc_clean}")
        endif()
        foreach(_flag_var
            CMAKE_C_FLAGS CMAKE_C_FLAGS_DEBUG CMAKE_C_FLAGS_RELEASE
            CMAKE_C_FLAGS_RELWITHDEBINFO CMAKE_C_FLAGS_MINSIZEREL)
            if(DEFINED ${_flag_var})
                string(REGEX REPLACE "/RTC[1csu]+" "" ${_flag_var} "${${_flag_var}}")
                string(REGEX REPLACE "/O(1|2|x|b1|b2)" "" ${_flag_var} "${${_flag_var}}")
                string(REPLACE "/GL" "" ${_flag_var} "${${_flag_var}}")
            endif()
        endforeach()
    endif()
endif()

set(_CFC_SINGLE_THREADED FALSE)
if(_CFC_THREADING_UPPER MATCHES "^(SINGLE-THREADED|SINGLETHREADED|SINGLE|OFF|FALSE|0)$")
    set(_CFC_SINGLE_THREADED TRUE)
    set(CFS_THREADING "Single-threaded" CACHE STRING "" FORCE)
    set(C_ABSTRACT_HTTP_THREADING "Single-threaded" CACHE STRING "" FORCE)
    set(C_ORM_THREADING OFF CACHE BOOL "" FORCE)
    set(CDD_THREADING "Single-threaded" CACHE STRING "" FORCE)
else()
    set(CFS_THREADING "Multi-threaded" CACHE STRING "" FORCE)
    set(C_ABSTRACT_HTTP_THREADING "Multi-threaded" CACHE STRING "" FORCE)
    set(C_ORM_THREADING ON CACHE BOOL "" FORCE)
    set(CDD_THREADING "Multi-threaded" CACHE STRING "" FORCE)
    if(NOT WIN32 AND NOT EMSCRIPTEN AND NOT CMAKE_SYSTEM_NAME STREQUAL "DOS")
        set(THREADS_PREFER_PTHREAD_FLAG ON)
        find_package(Threads REQUIRED)
    endif()
endif()

set(_CFC_IPO_SUPPORTED FALSE)
if((CFC_LTO OR CMAKE_INTERPROCEDURAL_OPTIMIZATION)
   AND _CFC_RTC_FLAG STREQUAL ""
   AND NOT (APPLE AND CMAKE_C_COMPILER_ID STREQUAL "GNU"))
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _CFC_IPO_SUPPORTED OUTPUT _CFC_IPO_ERR)
    if(NOT _CFC_IPO_SUPPORTED)
        message(WARNING "IPO/LTO requested but not supported: ${_CFC_IPO_ERR}")
    endif()
endif()

# ==============================================================================
# Strict Private Warning Interface Target (Zero -Wno-*, Zero /wd*, Zero Pragmas)
# ==============================================================================
add_library(cfc_build_flags INTERFACE)

if(_CFC_IS_MSVC_FRONTEND)
    target_compile_options(cfc_build_flags INTERFACE "/W4" "/WX")
    if(NOT _CFC_RTC_FLAG STREQUAL "")
        target_compile_options(cfc_build_flags INTERFACE
            "/Od"
            "/Ob0"
            "${_CFC_RTC_FLAG}"
        )
    endif()
elseif(_CFC_IS_GNU_FRONTEND)
    if(NOT EMSCRIPTEN)
        target_compile_options(cfc_build_flags INTERFACE "-ansi" "-pedantic")
    endif()
    target_compile_options(cfc_build_flags INTERFACE
        "-Wall"
        "-Wextra"
        "-Werror"
        "-Wformat=2"
        "-Wshadow"
        "-Wwrite-strings"
        "-Wstrict-prototypes"
        "-Wmissing-prototypes"
        "-Wold-style-definition"
        "-Wredundant-decls"
        "-Wnested-externs"
        "-Wdeclaration-after-statement"
    )
    if(CFC_ENABLE_ASAN)
        target_compile_options(cfc_build_flags INTERFACE "-fsanitize=address" "-fno-omit-frame-pointer" "-g")
        target_link_options(cfc_build_flags INTERFACE "-fsanitize=address")
    endif()
    if(CFC_ENABLE_UBSAN)
        target_compile_options(cfc_build_flags INTERFACE "-fsanitize=undefined" "-fno-omit-frame-pointer" "-g")
        target_link_options(cfc_build_flags INTERFACE "-fsanitize=undefined")
    endif()
endif()

if(WIN32)
    if(_CFC_CHARSET_UPPER STREQUAL "UNICODE")
        target_compile_definitions(cfc_build_flags INTERFACE UNICODE _UNICODE)
    else()
        target_compile_definitions(cfc_build_flags INTERFACE _MBCS)
    endif()
endif()

if(CFC_IS_TOP_LEVEL AND _CFC_IS_GNU_FRONTEND AND CFC_ENABLE_COVERAGE)
    add_library(cfc_coverage_flags INTERFACE)
    target_compile_options(cfc_coverage_flags INTERFACE "--coverage" "-O0" "-g")
    target_link_options(cfc_coverage_flags INTERFACE "--coverage")
endif()

# ==============================================================================
# FetchContent_MakeAvailable Dependency Resolution (Always master, local-first)
# ==============================================================================
set(FETCHCONTENT_UPDATES_DISCONNECTED ON CACHE BOOL "Do not update FetchContent dependencies on reconfigure")
include(FetchContent)

if(DEFINED FETCHCONTENT_SOURCE_DIR_C_FS AND NOT DEFINED FETCHCONTENT_SOURCE_DIR_CFS)
    set(FETCHCONTENT_SOURCE_DIR_CFS "${FETCHCONTENT_SOURCE_DIR_C_FS}" CACHE PATH "" FORCE)
endif()
if(DEFINED FETCHCONTENT_SOURCE_DIR_C-STR-SPAN AND NOT DEFINED FETCHCONTENT_SOURCE_DIR_C_STR_SPAN)
    set(FETCHCONTENT_SOURCE_DIR_C_STR_SPAN "${FETCHCONTENT_SOURCE_DIR_C-STR-SPAN}" CACHE PATH "" FORCE)
endif()
if(DEFINED FETCHCONTENT_SOURCE_DIR_CDD-C AND NOT DEFINED FETCHCONTENT_SOURCE_DIR_CDD_C)
    set(FETCHCONTENT_SOURCE_DIR_CDD_C "${FETCHCONTENT_SOURCE_DIR_CDD-C}" CACHE PATH "" FORCE)
endif()
if(DEFINED FETCHCONTENT_SOURCE_DIR_C_ABSTRACT_HTTP AND NOT DEFINED FETCHCONTENT_SOURCE_DIR_C-ABSTRACT-HTTP)
    set(FETCHCONTENT_SOURCE_DIR_C-ABSTRACT-HTTP "${FETCHCONTENT_SOURCE_DIR_C_ABSTRACT_HTTP}" CACHE PATH "" FORCE)
endif()
if(DEFINED FETCHCONTENT_SOURCE_DIR_C_ORM AND NOT DEFINED FETCHCONTENT_SOURCE_DIR_C-ORM)
    set(FETCHCONTENT_SOURCE_DIR_C-ORM "${FETCHCONTENT_SOURCE_DIR_C_ORM}" CACHE PATH "" FORCE)
endif()

macro(cfc_use_local_repo_if_exists NAME DIR)
    string(TOUPPER "${NAME}" _CFC_DEP_UPPER)
    if(NOT DEFINED FETCHCONTENT_SOURCE_DIR_${_CFC_DEP_UPPER})
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../${DIR}/CMakeLists.txt")
            set(FETCHCONTENT_SOURCE_DIR_${_CFC_DEP_UPPER} "${CMAKE_CURRENT_SOURCE_DIR}/../${DIR}" CACHE PATH "Local ${NAME}" FORCE)
        endif()
    endif()
endmacro()

cfc_use_local_repo_if_exists(c-ci c-ci)
cfc_use_local_repo_if_exists(c_str_span c-str-span)
cfc_use_local_repo_if_exists(c89stringutils c89stringutils)
cfc_use_local_repo_if_exists(cfs c-fs)
cfc_use_local_repo_if_exists(parson parson)
cfc_use_local_repo_if_exists(greatest greatest)
cfc_use_local_repo_if_exists(c-abstract-http c-abstract-http)
cfc_use_local_repo_if_exists(cdd_c cdd-c)
cfc_use_local_repo_if_exists(c-orm c-orm)

FetchContent_Declare(
    c-ci
    GIT_REPOSITORY https://github.com/SamuelMarks/c-ci.git
    GIT_TAG        master
)
FetchContent_Declare(
    c_str_span
    GIT_REPOSITORY https://github.com/SamuelMarks/c-str-span.git
    GIT_TAG        master
)
FetchContent_Declare(
    c89stringutils
    GIT_REPOSITORY https://github.com/offscale/c89stringutils.git
    GIT_TAG        master
)
FetchContent_Declare(
    cfs
    GIT_REPOSITORY https://github.com/SamuelMarks/c-fs.git
    GIT_TAG        master
)
FetchContent_Declare(
    greatest
    GIT_REPOSITORY https://github.com/SamuelMarks/greatest.git
    GIT_TAG        master
)
FetchContent_Declare(
    c-abstract-http
    GIT_REPOSITORY https://github.com/SamuelMarks/c-abstract-http.git
    GIT_TAG        master
)
FetchContent_Declare(
    cdd_c
    GIT_REPOSITORY https://github.com/SamuelMarks/cdd-c.git
    GIT_TAG        master
)
FetchContent_Declare(
    c-orm
    GIT_REPOSITORY https://github.com/SamuelMarks/c-orm.git
    GIT_TAG        master
)

include(CTest)
if(DEFINED C_FRONTEND_CORE_BUILD_TESTING AND NOT C_FRONTEND_CORE_BUILD_TESTING)
    set(BUILD_TESTING OFF)
endif()
set(_CFC_SAVED_BUILD_TESTING "${BUILD_TESTING}")
if(_CFC_IS_MSVC_FRONTEND AND NOT _CFC_RTC_FLAG STREQUAL "")
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION FALSE)
endif()
set(_CFC_SAVED_IPO "${CMAKE_INTERPROCEDURAL_OPTIMIZATION}")
set(_CFC_STATIC_CAH_IN_DLL FALSE)
if(_CFC_IS_MSVC_FRONTEND AND BUILD_SHARED_LIBS AND
   (_CFC_CRT_UPPER STREQUAL "STATIC" OR _CFC_CRT_UPPER STREQUAL "MT" OR
    _CFC_MSVC_RUNTIME_LIBRARY MATCHES "^MultiThreaded(Debug)?$"))
    set(_CFC_STATIC_CAH_IN_DLL TRUE)
endif()

set(BUILD_TESTING OFF CACHE BOOL "Disable subproject tests" FORCE)
set(C_STR_SPAN_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(C_STR_SPAN_INSTALL OFF CACHE BOOL "" FORCE)
set(C89STRINGUTILS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(C89STRINGUTILS_INSTALL OFF CACHE BOOL "" FORCE)
set(CFS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(CFS_INSTALL OFF CACHE BOOL "" FORCE)
set(GREATEST_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(C_ABSTRACT_HTTP_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(C_CDD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(C_CDD_INSTALL OFF CACHE BOOL "" FORCE)
set(C_ORM_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(c-ci)
if(NOT TARGET c_str_span)
    FetchContent_MakeAvailable(c_str_span)
endif()
if(NOT TARGET c89stringutils)
    FetchContent_MakeAvailable(c89stringutils)
endif()
if(NOT TARGET cfs)
    FetchContent_MakeAvailable(cfs)
endif()
if(NOT TARGET greatest)
    FetchContent_MakeAvailable(greatest)
endif()
if(NOT TARGET c-abstract-http)
    if(_CFC_STATIC_CAH_IN_DLL)
        set(_CFC_SAVED_BSL "${BUILD_SHARED_LIBS}")
        set(BUILD_SHARED_LIBS OFF)
        FetchContent_MakeAvailable(c-abstract-http)
        set(BUILD_SHARED_LIBS "${_CFC_SAVED_BSL}")
    else()
        FetchContent_MakeAvailable(c-abstract-http)
    endif()
endif()
if(NOT TARGET c_cdd)
    FetchContent_MakeAvailable(cdd_c)
endif()
if(CFC_ENABLE_ROOM)
    if(NOT TARGET c-orm)
        FetchContent_MakeAvailable(c-orm)
    endif()
endif()

# Restore strict C90 & testing settings after subproject configuration
set(CMAKE_C_STANDARD 90)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(EMSCRIPTEN)
    set(CMAKE_C_EXTENSIONS ON)
else()
    set(CMAKE_C_EXTENSIONS OFF)
endif()
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION "${_CFC_SAVED_IPO}")
set(BUILD_TESTING "${_CFC_SAVED_BUILD_TESTING}" CACHE BOOL "Build c-frontend-core test suite" FORCE)
if(_CFC_IS_MSVC_FRONTEND AND NOT _CFC_MSVC_RUNTIME_LIBRARY STREQUAL "")
    set(CMAKE_MSVC_RUNTIME_LIBRARY "${_CFC_MSVC_RUNTIME_LIBRARY}")
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/bin" "${CMAKE_BINARY_DIR}/lib")

# Consume optional CI cross-project cache variables to prevent unused-CLI warnings
foreach(_cfc_unused_var
    CDD_DEPS
    CMAKE_CXX_COMPILER
    FETCHCONTENT_SOURCE_DIR_PARSON
    FETCHCONTENT_SOURCE_DIR_AUTO_WIN_MSVC
    FETCHCONTENT_SOURCE_DIR_AUTO-WIN-MSVC)
    if(DEFINED ${_cfc_unused_var})
        set(_cfc_ignore "${${_cfc_unused_var}}")
    endif()
endforeach()
unset(_cfc_ignore)

# Exclude upstream subproject CLI/fixture executables from our top-level ALL target
foreach(_sub_exe cdd-c cdd-c-transform c_orm_standalone_fixtures c_orm_legacy_cdd_db)
    if(TARGET ${_sub_exe})
        set_target_properties(${_sub_exe} PROPERTIES EXCLUDE_FROM_ALL TRUE)
    endif()
endforeach()

# Align dependency DLL output directories & MSVC CRT properties for Windows / Wine execution
foreach(_dep_tgt cfs c_str_span c89stringutils parson sqlite3 libcurl c-abstract-http c_cdd c-orm c-orm-async)
    if(TARGET ${_dep_tgt})
        get_target_property(_dep_type ${_dep_tgt} TYPE)
        get_target_property(_dep_imp ${_dep_tgt} IMPORTED)
        if(NOT _dep_imp AND NOT _dep_type STREQUAL "INTERFACE_LIBRARY")
            if(WIN32)
                set_target_properties(${_dep_tgt} PROPERTIES
                    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
                    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
                    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
                )
            endif()
            if(_CFC_IS_MSVC_FRONTEND AND NOT _CFC_MSVC_RUNTIME_LIBRARY STREQUAL "")
                set_target_properties(${_dep_tgt} PROPERTIES
                    MSVC_RUNTIME_LIBRARY "${_CFC_MSVC_RUNTIME_LIBRARY}"
                )
            endif()
        endif()
    endif()
endforeach()

if(APPLE AND CMAKE_C_COMPILER_ID STREQUAL "GNU" AND TARGET c-abstract-http)
    # Apple's macOS SDK CoreFoundation.framework headers use C99 // comments and variadic macros
    set_target_properties(c-abstract-http PROPERTIES C_EXTENSIONS ON)
    get_target_property(_cah_copts c-abstract-http COMPILE_OPTIONS)
    if(_cah_copts)
        list(REMOVE_ITEM _cah_copts "-Werror" "-pedantic" "-Wundef")
        set_target_properties(c-abstract-http PROPERTIES COMPILE_OPTIONS "${_cah_copts}")
    endif()
endif()

# Strip leaked -Wcast-qual / subproject -Werror from dependency interface flag targets
foreach(_flag_tgt c_cdd_internal_flags c_cdd_compiler_flags cdd_c_compiler_flags c_str_span_compiler_flags c89stringutils_compiler_flags)
    if(TARGET ${_flag_tgt})
        get_target_property(_iface_opts ${_flag_tgt} INTERFACE_COMPILE_OPTIONS)
        if(_iface_opts)
            list(REMOVE_ITEM _iface_opts
                "-Wcast-qual"
                "-Werror"
                "/WX"
                "$<$<BOOL:TRUE>:-Werror>"
                "$<$<BOOL:FALSE>:-Werror>"
                "$<$<BOOL:TRUE>:/WX>"
                "$<$<BOOL:FALSE>:/WX>"
            )
            string(REPLACE "-Werror;" "" _iface_opts "${_iface_opts}")
            string(REPLACE ";-Werror" "" _iface_opts "${_iface_opts}")
            string(REPLACE ";-Wcast-qual" "" _iface_opts "${_iface_opts}")
            string(REPLACE "-Wcast-qual;" "" _iface_opts "${_iface_opts}")
            string(REPLACE ";-WX" "" _iface_opts "${_iface_opts}")
            string(REPLACE ";/WX" "" _iface_opts "${_iface_opts}")
            if(EMSCRIPTEN)
                list(REMOVE_ITEM _iface_opts "-Wpedantic" "-pedantic")
                string(REPLACE ";-Wpedantic" "" _iface_opts "${_iface_opts}")
                string(REPLACE ";-pedantic" "" _iface_opts "${_iface_opts}")
            endif()
            set_target_properties(${_flag_tgt} PROPERTIES INTERFACE_COMPILE_OPTIONS "${_iface_opts}")
        endif()
    endif()
endforeach()

set(_CFC_ENABLE_TESTING FALSE)
if(CFC_IS_TOP_LEVEL AND BUILD_TESTING)
    set(_CFC_ENABLE_TESTING TRUE)
endif()

add_subdirectory(src)

include(cmake/cfc_packaging.cmake)
cfc_configure_packaging()

if(_CFC_ENABLE_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()
