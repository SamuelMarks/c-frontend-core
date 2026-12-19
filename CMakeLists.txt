cmake_minimum_required(VERSION 3.15...4.0)

foreach(_cfc_pol CMP0069 CMP0076 CMP0077 CMP0091 CMP0092 CMP0126 CMP0135 CMP0141)
    if(POLICY ${_cfc_pol})
        cmake_policy(SET ${_cfc_pol} NEW)
    endif()
endforeach()

if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    if(CMAKE_SYSTEM_NAME STREQUAL "Windows" OR CMAKE_SYSTEM_NAME STREQUAL "DOS")
        set(CMAKE_OSX_ARCHITECTURES "")
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
        set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    endif()
endif()

project(c_frontend_core VERSION 0.1.0 LANGUAGES C)

if(DEFINED PROJECT_IS_TOP_LEVEL)
    set(CFC_IS_TOP_LEVEL "${PROJECT_IS_TOP_LEVEL}")
else()
    string(COMPARE EQUAL "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_SOURCE_DIR}" CFC_IS_TOP_LEVEL)
endif()

set(_CFC_IS_DOS FALSE)
if(CMAKE_SYSTEM_NAME STREQUAL "DOS" OR DOS)
    set(_CFC_IS_DOS TRUE)
    if(NOT DEFINED CMAKE_INSTALL_LIBDIR)
        set(CMAKE_INSTALL_LIBDIR "lib" CACHE PATH "Object code libraries")
    endif()
endif()

if(MSVC AND CMAKE_HOST_UNIX)
    set(CMAKE_INCLUDE_SYSTEM_FLAG_C "-I")
    if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
        set(TRY_SYS_LIB OFF CACHE BOOL "Disable host system packages under Wine cross-compile" FORCE)
        foreach(_cfc_host_pkg SQLite3 CURL ZLIB Brotli)
            set(CMAKE_DISABLE_FIND_PACKAGE_${_cfc_host_pkg} ON CACHE BOOL "" FORCE)
        endforeach()
    endif()
endif()

# ==============================================================================
# 1. Build Variant & Modular Subsystem Options
# ==============================================================================
if(_CFC_IS_DOS)
    set(_cfc_default_charset "ANSI")
    set(_cfc_default_threading "Single-threaded")
elseif(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    set(_cfc_default_charset "UNICODE")
    set(_cfc_default_threading "Single-threaded")
else()
    set(_cfc_default_charset "UNICODE")
    set(_cfc_default_threading "Multi-threaded")
endif()

set(CFC_CRT_LINKAGE "Shared" CACHE STRING "CRT Linkage: Shared (/MD, /MDd) vs Static (/MT, /MTd)")
set_property(CACHE CFC_CRT_LINKAGE PROPERTY STRINGS "Shared" "Static")

set(CFC_CHARSET "${_cfc_default_charset}" CACHE STRING "Charset: UNICODE vs ANSI")
set_property(CACHE CFC_CHARSET PROPERTY STRINGS "UNICODE" "ANSI")

set(CFC_THREADING "${_cfc_default_threading}" CACHE STRING "Threading: Multi-threaded vs Single-threaded")
set_property(CACHE CFC_THREADING PROPERTY STRINGS "Multi-threaded" "Single-threaded")

set(CFC_MSVC_RTC "OFF" CACHE STRING "MSVC Runtime Checks (/RTC1, /RTCs, /RTCu, or OFF)")
set_property(CACHE CFC_MSVC_RTC PROPERTY STRINGS "OFF" "/RTC1" "/RTCs" "/RTCu" "RTC1" "RTCs" "RTCu")

option(CFC_LTO "Enable Link-Time Optimization (IPO/LTO)" OFF)
option(BUILD_SHARED_LIBS "Build shared libraries instead of static" OFF)
option(CFC_ENABLE_COVERAGE "Enable code coverage instrumentation (GCC/Clang)" OFF)
option(CFC_ENABLE_ASAN "Enable AddressSanitizer (GCC/Clang)" OFF)
option(CFC_ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer (GCC/Clang)" OFF)
option(CFC_INSTALL "Generate install and CMake package export rules" OFF)
option(C_FRONTEND_CORE_BUILD_TESTING "Build c-frontend-core test suite" ${CFC_IS_TOP_LEVEL})

# Modular subsystem toggles (all ON by default)
option(CFC_ENABLE_SIGNALS "Enable Reactive Signals & State Registry subsystem" ON)
option(CFC_ENABLE_ROUTER "Enable Router & Predictive Back subsystem" ON)
option(CFC_ENABLE_ROOM "Enable Room DB, DAO, Invalidation & Sync subsystem" ON)
option(CFC_ENABLE_DATA_SOURCE "Enable Reactive DataSource & Room Paging subsystem" ON)
option(CFC_ENABLE_FORMS "Enable Headless Reactive Forms, CVA & Wizard subsystem" ON)
option(CFC_ENABLE_PREFERENCES "Enable Cross-Platform Preferences & Encrypted Store subsystem" ON)
option(CFC_ENABLE_I18N "Enable Internationalization (I18n) & Formatters subsystem" ON)

# Acknowledge optional CI / cross-project CLI variables to prevent unused-CLI warnings
foreach(_cfc_cli_var
    CDD_CHARSET CDD_CRT_LINKAGE CDD_DEPS CDD_LTO CDD_MSVC_RTC CDD_THREADING
    CMAKE_CXX_COMPILER
    FETCHCONTENT_SOURCE_DIR_C_CI FETCHCONTENT_SOURCE_DIR_C-CI
    FETCHCONTENT_SOURCE_DIR_C_STR_SPAN FETCHCONTENT_SOURCE_DIR_C-STR-SPAN
    FETCHCONTENT_SOURCE_DIR_C89STRINGUTILS
    FETCHCONTENT_SOURCE_DIR_CFS FETCHCONTENT_SOURCE_DIR_C_FS FETCHCONTENT_SOURCE_DIR_C-FS
    FETCHCONTENT_SOURCE_DIR_CDD_C FETCHCONTENT_SOURCE_DIR_CDD-C FETCHCONTENT_SOURCE_DIR_C_CDD
    FETCHCONTENT_SOURCE_DIR_C_ORM FETCHCONTENT_SOURCE_DIR_C-ORM
    FETCHCONTENT_SOURCE_DIR_C_ABSTRACT_HTTP FETCHCONTENT_SOURCE_DIR_C-ABSTRACT-HTTP
    FETCHCONTENT_SOURCE_DIR_GREATEST
    FETCHCONTENT_SOURCE_DIR_PARSON
    FETCHCONTENT_SOURCE_DIR_AUTO_WIN_MSVC FETCHCONTENT_SOURCE_DIR_AUTO-WIN-MSVC)
    if(DEFINED ${_cfc_cli_var})
        set(_cfc_ignore "${${_cfc_cli_var}}")
    endif()
endforeach()
unset(_cfc_ignore)

# Resolve effective settings (honoring optional c-ci CDD_* matrix overrides)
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
if(DEFINED CDD_THREADING AND NOT CDD_THREADING STREQUAL "" AND NOT _CFC_IS_DOS)
    set(_cfc_effective_threading "${CDD_THREADING}")
endif()
string(TOUPPER "${_cfc_effective_threading}" _CFC_THREADING_UPPER)

set(_cfc_effective_rtc "${CFC_MSVC_RTC}")
if(DEFINED CDD_MSVC_RTC AND NOT CDD_MSVC_RTC STREQUAL "")
    set(_cfc_effective_rtc "${CDD_MSVC_RTC}")
endif()

# Strip incoming global coverage flags so FetchContent subprojects are not instrumented
if(CFC_IS_TOP_LEVEL
   AND "${CMAKE_C_FLAGS};${CMAKE_C_FLAGS_DEBUG};${CMAKE_EXE_LINKER_FLAGS};${CMAKE_SHARED_LINKER_FLAGS}"
       MATCHES "(--coverage|-fprofile-arcs|-ftest-coverage)")
    set(CFC_ENABLE_COVERAGE ON)
endif()
foreach(_cov_var
    CMAKE_C_FLAGS CMAKE_C_FLAGS_DEBUG CMAKE_C_FLAGS_RELEASE
    CMAKE_C_FLAGS_RELWITHDEBINFO CMAKE_C_FLAGS_MINSIZEREL
    CMAKE_EXE_LINKER_FLAGS CMAKE_EXE_LINKER_FLAGS_DEBUG
    CMAKE_SHARED_LINKER_FLAGS CMAKE_SHARED_LINKER_FLAGS_DEBUG)
    if(DEFINED ${_cov_var})
        string(REGEX REPLACE "(--coverage|-fprofile-arcs|-ftest-coverage)" "" ${_cov_var} "${${_cov_var}}")
    endif()
endforeach()

# ==============================================================================
# 2. Toolchain, CRT, RTC, Threading & LTO Normalization (Target-Scoped)
# ==============================================================================
set(_CFC_IS_WATCOM FALSE)
set(_CFC_IS_WATCOM_16 FALSE)
set(_CFC_IS_MSVC_FRONTEND FALSE)
set(_CFC_IS_GNU_FRONTEND FALSE)

if(CMAKE_C_COMPILER_ID MATCHES "Watcom")
    set(_CFC_IS_WATCOM TRUE)
    get_filename_component(_cfc_ow_cc "${CMAKE_C_COMPILER}" NAME)
    if(_cfc_ow_cc MATCHES "^wcl(\\.exe)?$"
       OR CMAKE_SYSTEM_PROCESSOR STREQUAL "I86"
       OR (DEFINED CMAKE_SIZEOF_VOID_P AND CMAKE_SIZEOF_VOID_P EQUAL 2))
        set(_CFC_IS_WATCOM_16 TRUE)
    endif()
    unset(_cfc_ow_cc)
elseif(MSVC AND NOT CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
    set(_CFC_IS_MSVC_FRONTEND TRUE)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang|ARMClang|LCC"
       OR CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
    set(_CFC_IS_GNU_FRONTEND TRUE)
endif()

# Ensure uniform Large Memory Model (-ml) across all 16-bit DOS subprojects so pointer ABIs match
if(CFC_IS_TOP_LEVEL AND _CFC_IS_WATCOM_16)
    string(REGEX REPLACE "(^| )-m[smch]( |$)" "\\1-ml\\2" CMAKE_C_FLAGS "${CMAKE_C_FLAGS}")
    if(NOT CMAKE_C_FLAGS MATCHES "(^| )-m[lh]( |$)")
        string(APPEND CMAKE_C_FLAGS " -ml")
    endif()
    string(REGEX REPLACE "(^| )-zc( |$)" " " CMAKE_C_FLAGS "${CMAKE_C_FLAGS}")
    string(REPLACE "-d2" "-d0" CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG}")
    string(REPLACE "-od" "-os" CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG}")
    string(REPLACE "debug all" "" CMAKE_EXE_LINKER_FLAGS_DEBUG "${CMAKE_EXE_LINKER_FLAGS_DEBUG}")
endif()

set(_CFC_CRT_IS_STATIC FALSE)
if(_CFC_CRT_UPPER STREQUAL "STATIC" OR _CFC_CRT_UPPER STREQUAL "MT" OR _CFC_CRT_UPPER STREQUAL "MTD")
    set(_CFC_CRT_IS_STATIC TRUE)
endif()

set(_CFC_MSVC_RUNTIME_LIBRARY "")
set(_CFC_MSVC_DEBUG_FORMAT "")
set(_CFC_RTC_FLAG "")

if(MSVC)
    if(_CFC_CRT_IS_STATIC)
        if(DEFINED CMAKE_MSVC_RUNTIME_LIBRARY AND CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "^MultiThreaded(Debug)?$")
            set(_CFC_MSVC_RUNTIME_LIBRARY "${CMAKE_MSVC_RUNTIME_LIBRARY}")
        else()
            set(_CFC_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        endif()
    else()
        if(DEFINED CMAKE_MSVC_RUNTIME_LIBRARY AND CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "^MultiThreaded(Debug)?DLL$")
            set(_CFC_MSVC_RUNTIME_LIBRARY "${CMAKE_MSVC_RUNTIME_LIBRARY}")
        else()
            set(_CFC_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
        endif()
    endif()

    if(POLICY CMP0141)
        if(DEFINED CMAKE_MSVC_DEBUG_INFORMATION_FORMAT AND NOT "${CMAKE_MSVC_DEBUG_INFORMATION_FORMAT}" STREQUAL "")
            set(_CFC_MSVC_DEBUG_FORMAT "${CMAKE_MSVC_DEBUG_INFORMATION_FORMAT}")
        elseif(CFC_IS_TOP_LEVEL AND CMAKE_HOST_UNIX
               AND NOT MSVC_VERSION LESS 1600
               AND NOT CMAKE_GENERATOR MATCHES "Visual Studio 8 2005")
            set(_CFC_MSVC_DEBUG_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
        endif()
    endif()

    if(CFC_IS_TOP_LEVEL AND MSVC_VERSION LESS 1600 AND DEFINED ENV{VCINSTALLDIR})
        file(GLOB _cfc_vc80_crt "$ENV{VCINSTALLDIR}/redist/Debug_NonRedist/x86/Microsoft.VC80.DebugCRT/*")
        if(_cfc_vc80_crt)
            file(MAKE_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
            file(COPY ${_cfc_vc80_crt} DESTINATION "${PROJECT_BINARY_DIR}/bin")
        endif()
        unset(_cfc_vc80_crt)
    endif()
endif()

if(_CFC_IS_MSVC_FRONTEND AND NOT _cfc_effective_rtc STREQUAL "" AND NOT _cfc_effective_rtc STREQUAL "OFF")
    string(REGEX REPLACE "^/" "" _cfc_rtc_clean "${_cfc_effective_rtc}")
    string(REGEX REPLACE "^[Rr][Tt][Cc]" "" _cfc_rtc_clean "${_cfc_rtc_clean}")
    set(_CFC_RTC_FLAG "/RTC${_cfc_rtc_clean}")
    if(CFC_IS_TOP_LEVEL)
        foreach(_flag_var
            CMAKE_C_FLAGS CMAKE_C_FLAGS_DEBUG CMAKE_C_FLAGS_RELEASE
            CMAKE_C_FLAGS_RELWITHDEBINFO CMAKE_C_FLAGS_MINSIZEREL)
            if(DEFINED ${_flag_var})
                string(REGEX REPLACE "([/-]RTC[1csu]+|[/-]O(1|2|x|b1|b2)|[/-]GL)" "" ${_flag_var} "${${_flag_var}}")
            endif()
        endforeach()
    endif()
endif()

set(_CFC_SINGLE_THREADED FALSE)
if(_CFC_IS_DOS OR _CFC_THREADING_UPPER MATCHES "^(SINGLE-THREADED|SINGLETHREADED|SINGLE|OFF|FALSE|0)$")
    set(_CFC_SINGLE_THREADED TRUE)
elseif(NOT WIN32 AND NOT EMSCRIPTEN AND NOT CMAKE_SYSTEM_NAME STREQUAL "WASI")
    set(THREADS_PREFER_PTHREAD_FLAG ON)
    find_package(Threads REQUIRED)
endif()

set(_CFC_IPO_SUPPORTED FALSE)
set(_CFC_USE_LLD FALSE)
if((CFC_LTO OR CDD_LTO OR CMAKE_INTERPROCEDURAL_OPTIMIZATION)
   AND _CFC_RTC_FLAG STREQUAL ""
   AND NOT _CFC_IS_WATCOM
   AND NOT _CFC_IS_DOS
   AND NOT (APPLE AND CMAKE_C_COMPILER_ID STREQUAL "GNU"))
    if(CMAKE_C_COMPILER_ID STREQUAL "Clang" AND NOT APPLE AND NOT MSVC AND NOT WIN32 AND NOT EMSCRIPTEN)
        find_program(_cfc_lld_prog NAMES ld.lld lld)
        if(_cfc_lld_prog)
            set(_CFC_USE_LLD TRUE)
        endif()
    endif()
    include(CheckIPOSupported)
    if(_CFC_USE_LLD)
        set(_cfc_saved_exe_lf "${CMAKE_EXE_LINKER_FLAGS}")
        set(_cfc_saved_sh_lf "${CMAKE_SHARED_LINKER_FLAGS}")
        string(APPEND CMAKE_EXE_LINKER_FLAGS " -fuse-ld=lld")
        string(APPEND CMAKE_SHARED_LINKER_FLAGS " -fuse-ld=lld")
    endif()
    check_ipo_supported(RESULT _CFC_IPO_SUPPORTED OUTPUT _CFC_IPO_ERR LANGUAGES C)
    if(_CFC_USE_LLD)
        set(CMAKE_EXE_LINKER_FLAGS "${_cfc_saved_exe_lf}")
        set(CMAKE_SHARED_LINKER_FLAGS "${_cfc_saved_sh_lf}")
        unset(_cfc_saved_exe_lf)
        unset(_cfc_saved_sh_lf)
    endif()
    if(NOT _CFC_IPO_SUPPORTED)
        message(WARNING "IPO/LTO requested but not supported: ${_CFC_IPO_ERR}")
    endif()
endif()

# ==============================================================================
# 3. Private Warning & Instrumentation Interface Targets + DRY Target Helpers
# ==============================================================================
add_library(cfc_build_flags INTERFACE)

if(_CFC_IS_MSVC_FRONTEND)
    target_compile_options(cfc_build_flags INTERFACE "/W4" "/WX")
    if(NOT DEFINED MSVC_VERSION OR MSVC_VERSION GREATER_EQUAL 1910)
        target_compile_options(cfc_build_flags INTERFACE "/permissive-")
    endif()
    if(NOT _CFC_RTC_FLAG STREQUAL "")
        target_compile_options(cfc_build_flags INTERFACE "/Od" "/Ob0" "${_CFC_RTC_FLAG}")
    endif()
elseif(_CFC_IS_WATCOM)
    if(_CFC_IS_WATCOM_16)
        target_compile_options(cfc_build_flags INTERFACE "-ml" "-os" "-d0" "-zm" "-zt=32")
    else()
        target_compile_options(cfc_build_flags INTERFACE "-zm" "-zc")
    endif()
    target_compile_options(cfc_build_flags INTERFACE "-w4" "-we")
    target_link_options(cfc_build_flags INTERFACE "SHELL:option eliminate")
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
        "-Wconversion"
        "-Wsign-conversion"
        "-Wcast-align"
        "-Wpointer-arith"
        "-Wundef"
        "-Wwrite-strings"
        "-Wstrict-prototypes"
        "-Wmissing-prototypes"
        "-Wmissing-declarations"
        "-Wold-style-definition"
        "-Wredundant-decls"
        "-Wnested-externs"
        "-Wdeclaration-after-statement"
        "-Wvla"
        "-Winit-self"
    )
    if(CMAKE_C_COMPILER_ID MATCHES "Clang")
        target_compile_options(cfc_build_flags INTERFACE "-Wshorten-64-to-32")
    endif()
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

function(cfc_apply_target_common target_name)
    get_target_property(_tgt_type "${target_name}" TYPE)
    if(_tgt_type MATCHES "^(STATIC_LIBRARY|SHARED_LIBRARY|OBJECT_LIBRARY)$")
        if(NOT WIN32 AND NOT CYGWIN AND NOT MINGW AND NOT _CFC_IS_WATCOM AND NOT _CFC_IS_DOS)
            set_property(TARGET "${target_name}" PROPERTY POSITION_INDEPENDENT_CODE ON)
        endif()
    endif()
    if(MSVC)
        if(NOT _CFC_MSVC_RUNTIME_LIBRARY STREQUAL "")
            set_property(TARGET "${target_name}" PROPERTY MSVC_RUNTIME_LIBRARY "${_CFC_MSVC_RUNTIME_LIBRARY}")
        endif()
        if(POLICY CMP0141 AND NOT _CFC_MSVC_DEBUG_FORMAT STREQUAL "")
            set_property(TARGET "${target_name}" PROPERTY MSVC_DEBUG_INFORMATION_FORMAT "${_CFC_MSVC_DEBUG_FORMAT}")
        endif()
        if(CMAKE_HOST_UNIX AND _tgt_type MATCHES "^(EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY)$")
            target_link_options("${target_name}" PRIVATE "/MANIFEST:NO" "/INCREMENTAL:NO")
        endif()
    endif()
    if(CFC_IS_TOP_LEVEL)
        get_target_property(_tgt_bdir "${target_name}" BINARY_DIR)
        get_filename_component(_real_proj_bdir "${PROJECT_BINARY_DIR}" REALPATH)
        get_filename_component(_real_tgt_bdir "${_tgt_bdir}" REALPATH)
        string(FIND "${_real_tgt_bdir}/" "${_real_proj_bdir}/" _bdir_prefix_pos)
        if(_bdir_prefix_pos EQUAL 0)
            file(MAKE_DIRECTORY "${PROJECT_BINARY_DIR}/bin" "${PROJECT_BINARY_DIR}/lib")
            set_target_properties("${target_name}" PROPERTIES
                RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin"
                LIBRARY_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/lib"
                ARCHIVE_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/lib"
            )
        endif()
    endif()
endfunction()

function(cfc_configure_target target_name)
    if(NOT TARGET "${target_name}")
        return()
    endif()
    get_target_property(_tgt_type "${target_name}" TYPE)
    if(_tgt_type STREQUAL "INTERFACE_LIBRARY")
        return()
    endif()

    cfc_apply_target_common("${target_name}")
    target_link_libraries("${target_name}" PRIVATE $<BUILD_INTERFACE:cfc_build_flags>)

    if(TARGET cfc_coverage_flags)
        if(_tgt_type STREQUAL "EXECUTABLE")
            target_link_options("${target_name}" PRIVATE "--coverage")
        else()
            target_link_libraries("${target_name}" PRIVATE $<BUILD_INTERFACE:cfc_coverage_flags>)
        endif()
    endif()

    if(NOT _CFC_IS_WATCOM AND "c_std_90" IN_LIST CMAKE_C_COMPILE_FEATURES)
        set_property(TARGET "${target_name}" PROPERTY C_STANDARD 90)
        if(EMSCRIPTEN)
            set_property(TARGET "${target_name}" PROPERTY C_EXTENSIONS ON)
        else()
            set_property(TARGET "${target_name}" PROPERTY C_EXTENSIONS OFF)
        endif()
        if(NOT DEFINED MSVC_VERSION OR MSVC_VERSION GREATER 1900)
            set_property(TARGET "${target_name}" PROPERTY C_STANDARD_REQUIRED ON)
        endif()
    endif()

    if(_CFC_IPO_SUPPORTED)
        set_property(TARGET "${target_name}" PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
        if(_CFC_USE_LLD AND _tgt_type MATCHES "^(EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY)$")
            target_link_options("${target_name}" PRIVATE "-fuse-ld=lld")
        endif()
    endif()

    if(_tgt_type STREQUAL "EXECUTABLE")
        if(EMSCRIPTEN)
            target_link_options("${target_name}" PRIVATE "-sSTACK_SIZE=1048576")
        elseif(_CFC_IS_DOS AND _CFC_IS_WATCOM AND NOT CMAKE_EXE_LINKER_FLAGS MATCHES "stack=")
            if(_CFC_IS_WATCOM_16)
                target_link_options("${target_name}" PRIVATE "SHELL:option stack=16384")
            else()
                target_link_options("${target_name}" PRIVATE "SHELL:option stack=65536")
            endif()
        endif()
    endif()
endfunction()

function(cfc_strip_flags target_name prop_name)
    get_target_property(_opts "${target_name}" "${prop_name}")
    if(NOT _opts)
        return()
    endif()
    set(_remove_tokens -Werror /WX -WX ${ARGN})
    list(REMOVE_ITEM _opts ${_remove_tokens})
    foreach(_tok IN LISTS _remove_tokens)
        string(REPLACE "+" "\\+" _tok_re "${_tok}")
        string(REGEX REPLACE "\\$<\\$<BOOL:(TRUE|FALSE)>:${_tok_re}>" "" _opts "${_opts}")
        string(REGEX REPLACE "(:|;)${_tok_re}(;|>)" "\\1\\2" _opts "${_opts}")
        string(REGEX REPLACE "(:|;)${_tok_re}(;|>)" "\\1\\2" _opts "${_opts}")
    endforeach()
    string(REGEX REPLACE ":;" ":" _opts "${_opts}")
    string(REGEX REPLACE ";>" ">" _opts "${_opts}")
    string(REGEX REPLACE ";+" ";" _opts "${_opts}")
    set_property(TARGET "${target_name}" PROPERTY "${prop_name}" "${_opts}")
endfunction()

function(cfc_configure_dep_target target_name)
    if(NOT TARGET "${target_name}")
        return()
    endif()
    get_target_property(_is_alias "${target_name}" ALIASED_TARGET)
    if(_is_alias)
        return()
    endif()
    get_target_property(_inc "${target_name}" INTERFACE_INCLUDE_DIRECTORIES)
    if(_inc)
        set_target_properties("${target_name}" PROPERTIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${_inc}")
    endif()
    if(_CFC_IS_WATCOM)
        cfc_strip_flags("${target_name}" INTERFACE_LINK_OPTIONS -ml -mm -ms -mc -mh -mf)
    endif()
    get_target_property(_is_imp "${target_name}" IMPORTED)
    get_target_property(_tgt_type "${target_name}" TYPE)
    if(_is_imp OR _tgt_type STREQUAL "INTERFACE_LIBRARY")
        return()
    endif()
    cfc_apply_target_common("${target_name}")
    cfc_strip_flags("${target_name}" COMPILE_OPTIONS)
    if(APPLE AND (CMAKE_C_COMPILER_ID STREQUAL "GNU" OR "${target_name}" STREQUAL "c-abstract-http"))
        set_property(TARGET "${target_name}" PROPERTY C_EXTENSIONS ON)
        cfc_strip_flags("${target_name}" COMPILE_OPTIONS -pedantic -Wpedantic -Wundef)
    endif()
endfunction()

# ==============================================================================
# 4. Dependency Resolution (FetchContent_MakeAvailable, master, local-first)
# ==============================================================================
set(_CFC_ENABLE_TESTING FALSE)
if(CFC_IS_TOP_LEVEL)
    include(CTest)
    if(BUILD_TESTING AND C_FRONTEND_CORE_BUILD_TESTING)
        set(_CFC_ENABLE_TESTING TRUE)
    endif()
endif()

set(_CFC_NEED_CDD FALSE)
if(CFC_ENABLE_ROOM OR CFC_ENABLE_PREFERENCES OR CFC_ENABLE_I18N)
    set(_CFC_NEED_CDD TRUE)
endif()

set(_CFC_STATIC_CAH_IN_DLL FALSE)
if(_CFC_IS_MSVC_FRONTEND AND BUILD_SHARED_LIBS AND NOT _CFC_IS_DOS AND
   (_CFC_CRT_IS_STATIC OR _CFC_MSVC_RUNTIME_LIBRARY MATCHES "^MultiThreaded(Debug)?$"))
    set(_CFC_STATIC_CAH_IN_DLL TRUE)
endif()

if(_CFC_CRT_IS_STATIC)
    set(_cfc_dep_crt "Static")
    set(_cfc_dep_crt_orm "static")
else()
    set(_cfc_dep_crt "Shared")
    set(_cfc_dep_crt_orm "dynamic")
endif()

if(_CFC_SINGLE_THREADED)
    set(_cfc_dep_threading "Single-threaded")
    set(_cfc_dep_orm_threading OFF)
else()
    set(_cfc_dep_threading "Multi-threaded")
    set(_cfc_dep_orm_threading ON)
endif()

set(_cfc_dep_rtc "OFF")
set(_cfc_dep_rtc_orm "OFF")
if(NOT _CFC_RTC_FLAG STREQUAL "")
    string(REGEX REPLACE "^/" "" _cfc_dep_rtc "${_CFC_RTC_FLAG}")
    string(REGEX REPLACE "^/?RTC" "" _cfc_dep_rtc_orm "${_CFC_RTC_FLAG}")
endif()

if(_CFC_IS_MSVC_FRONTEND)
    foreach(_crt_str_var C_ABSTRACT_HTTP_CRT_LINKAGE CFS_CRT_LINKAGE C89STRINGUTILS_CRT_LINKAGE)
        set(${_crt_str_var} "${_cfc_dep_crt}" CACHE STRING "" FORCE)
    endforeach()
    set(C_ABSTRACT_HTTP_STATIC_CRT ${_CFC_CRT_IS_STATIC} CACHE BOOL "" FORCE)
    if(_CFC_ENABLE_TESTING)
        set(GREATEST_USE_STATIC_CRT ${_CFC_CRT_IS_STATIC} CACHE BOOL "" FORCE)
        set(GREATEST_CRT_LINKAGE "${_cfc_dep_crt}" CACHE STRING "" FORCE)
    endif()
    if(_CFC_NEED_CDD)
        set(C_CDD_CRT_LINKAGE "${_cfc_dep_crt}" CACHE STRING "" FORCE)
        set(C_CDD_STATIC_CRT ${_CFC_CRT_IS_STATIC} CACHE BOOL "" FORCE)
        set(C_STR_SPAN_CRT_LINKAGE "${_cfc_dep_crt}" CACHE STRING "" FORCE)
    endif()
    if(CFC_ENABLE_ROOM)
        set(C_ORM_CRT_LINKAGE "${_cfc_dep_crt_orm}" CACHE STRING "" FORCE)
    endif()

    foreach(_rtc_var CFS_MSVC_RTC C_ABSTRACT_HTTP_MSVC_RTC C89STRINGUTILS_MSVC_RTC)
        set(${_rtc_var} "${_cfc_dep_rtc}" CACHE STRING "" FORCE)
    endforeach()
    if(_CFC_ENABLE_TESTING)
        set(GREATEST_MSVC_RTC "${_cfc_dep_rtc}" CACHE STRING "" FORCE)
    endif()
    if(_CFC_NEED_CDD)
        set(C_CDD_MSVC_RTC "${_cfc_dep_rtc}" CACHE STRING "" FORCE)
        set(C_STR_SPAN_MSVC_RTC "${_cfc_dep_rtc}" CACHE STRING "" FORCE)
    endif()
    if(CFC_ENABLE_ROOM)
        set(C_ORM_MSVC_RTC "${_cfc_dep_rtc_orm}" CACHE STRING "" FORCE)
    endif()
endif()

foreach(_cs_var CFS_CHARSET C_ABSTRACT_HTTP_CHARSET)
    set(${_cs_var} "${_CFC_CHARSET_UPPER}" CACHE STRING "" FORCE)
endforeach()
if(_CFC_ENABLE_TESTING)
    set(GREATEST_CHARSET "${_CFC_CHARSET_UPPER}" CACHE STRING "" FORCE)
endif()
if(_CFC_NEED_CDD)
    set(C_CDD_CHARSET "${_CFC_CHARSET_UPPER}" CACHE STRING "" FORCE)
endif()
if(CFC_ENABLE_ROOM)
    set(C_ORM_CHARSET "${_CFC_CHARSET_UPPER}" CACHE STRING "" FORCE)
endif()

foreach(_thr_var CFS_THREADING C_ABSTRACT_HTTP_THREADING)
    set(${_thr_var} "${_cfc_dep_threading}" CACHE STRING "" FORCE)
endforeach()
if(_CFC_ENABLE_TESTING)
    set(GREATEST_THREADING "${_cfc_dep_threading}" CACHE STRING "" FORCE)
endif()
if(_CFC_NEED_CDD)
    set(C_CDD_THREADING "${_cfc_dep_threading}" CACHE STRING "" FORCE)
    set(CDD_THREADING "${_cfc_dep_threading}" CACHE STRING "" FORCE)
endif()
if(CFC_ENABLE_ROOM)
    set(C_ORM_THREADING ${_cfc_dep_orm_threading} CACHE BOOL "" FORCE)
    set(C_ORM_ENABLE_TEST_ALLOCATOR ${_CFC_ENABLE_TESTING} CACHE BOOL "" FORCE)
endif()

foreach(_sub_off_var
    C89STRINGUTILS_BUILD_TESTING C89STRINGUTILS_INSTALL
    CFS_BUILD_TESTING CFS_INSTALL
    C_ABSTRACT_HTTP_BUILD_TESTING C_ABSTRACT_HTTP_INSTALL)
    set(${_sub_off_var} OFF CACHE BOOL "" FORCE)
endforeach()
if(_CFC_ENABLE_TESTING)
    set(GREATEST_BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(GREATEST_INSTALL OFF CACHE BOOL "" FORCE)
endif()
if(_CFC_NEED_CDD)
    foreach(_cdd_off_var
        C_CDD_BUILD_TESTS C_CDD_INSTALL
        C_STR_SPAN_BUILD_TESTING C_STR_SPAN_INSTALL)
        set(${_cdd_off_var} OFF CACHE BOOL "" FORCE)
    endforeach()
endif()
if(CFC_ENABLE_ROOM)
    foreach(_orm_off_var
        C_ORM_TESTING C_ORM_BUILD_TESTING C_ORM_BUILD_TESTS
        C_ORM_BUILD_EXAMPLES C_ORM_BUILD_CLI C_ORM_INSTALL)
        set(${_orm_off_var} OFF CACHE BOOL "" FORCE)
    endforeach()
endif()

set(FETCHCONTENT_UPDATES_DISCONNECTED ON CACHE BOOL "Do not update FetchContent dependencies on reconfigure")
include(FetchContent)

function(cfc_bind_local_dep dep_name local_dir)
    string(TOUPPER "${dep_name}" _dep_upper)
    foreach(_alt IN LISTS ARGN)
        if(DEFINED FETCHCONTENT_SOURCE_DIR_${_alt}
           AND NOT "${FETCHCONTENT_SOURCE_DIR_${_alt}}" STREQUAL "")
            set(FETCHCONTENT_SOURCE_DIR_${_dep_upper} "${FETCHCONTENT_SOURCE_DIR_${_alt}}" CACHE PATH "" FORCE)
        endif()
    endforeach()
    if(DEFINED FETCHCONTENT_SOURCE_DIR_${_dep_upper}
       AND NOT "${FETCHCONTENT_SOURCE_DIR_${_dep_upper}}" STREQUAL ""
       AND NOT EXISTS "${FETCHCONTENT_SOURCE_DIR_${_dep_upper}}")
        unset(FETCHCONTENT_SOURCE_DIR_${_dep_upper} CACHE)
    endif()
    if(NOT DEFINED FETCHCONTENT_SOURCE_DIR_${_dep_upper}
       OR "${FETCHCONTENT_SOURCE_DIR_${_dep_upper}}" STREQUAL "")
        foreach(_search_root "${PROJECT_SOURCE_DIR}/.." "${CMAKE_SOURCE_DIR}/..")
            foreach(_cand_name "${local_dir}" "${dep_name}")
                set(_cand_dir "${_search_root}/${_cand_name}")
                if(EXISTS "${_cand_dir}/CMakeLists.txt")
                    set(_valid_local TRUE)
                    if("${dep_name}" STREQUAL "cdd_c")
                        file(READ "${_cand_dir}/CMakeLists.txt" _cdd_cmake_txt)
                        if(NOT _cdd_cmake_txt MATCHES "c_cdd")
                            set(_valid_local FALSE)
                        endif()
                    endif()
                    if(_valid_local)
                        get_filename_component(_cand_abs "${_cand_dir}" ABSOLUTE)
                        set(FETCHCONTENT_SOURCE_DIR_${_dep_upper} "${_cand_abs}" CACHE PATH "Local ${dep_name}" FORCE)
                        break()
                    endif()
                endif()
            endforeach()
            if(DEFINED FETCHCONTENT_SOURCE_DIR_${_dep_upper}
               AND NOT "${FETCHCONTENT_SOURCE_DIR_${_dep_upper}}" STREQUAL "")
                break()
            endif()
        endforeach()
    endif()
    if(CYGWIN AND DEFINED CACHE{FETCHCONTENT_SOURCE_DIR_${_dep_upper}})
        file(TO_CMAKE_PATH "$CACHE{FETCHCONTENT_SOURCE_DIR_${_dep_upper}}" _cyg_val)
        if(_cyg_val MATCHES "^([a-zA-Z]):/(.*)")
            string(TOLOWER "${CMAKE_MATCH_1}" _cyg_drive)
            set(FETCHCONTENT_SOURCE_DIR_${_dep_upper} "/cygdrive/${_cyg_drive}/${CMAKE_MATCH_2}" CACHE PATH "Local ${dep_name}" FORCE)
        endif()
    endif()
endfunction()

macro(cfc_fetch_dep target_name dep_name local_dir repo_slug)
    cfc_bind_local_dep("${dep_name}" "${local_dir}" ${ARGN})
    if(NOT TARGET "${target_name}")
        FetchContent_Declare(
            ${dep_name}
            GIT_REPOSITORY "https://github.com/${repo_slug}.git"
            GIT_TAG        master
        )
        FetchContent_MakeAvailable(${dep_name})
    endif()
endmacro()

set(_cfc_had_build_testing FALSE)
if(DEFINED BUILD_TESTING)
    set(_cfc_had_build_testing TRUE)
    set(_cfc_saved_build_testing "${BUILD_TESTING}")
endif()
set(BUILD_TESTING OFF CACHE BOOL "Disable subproject tests" FORCE)

cfc_fetch_dep(c89stringutils  c89stringutils  c89stringutils  offscale/c89stringutils)
cfc_fetch_dep(cfs             cfs             c-fs            SamuelMarks/c-fs            C-FS C_FS)
if(_CFC_ENABLE_TESTING)
    cfc_fetch_dep(greatest    greatest        greatest        SamuelMarks/greatest)
endif()
if(_CFC_NEED_CDD)
    cfc_bind_local_dep(c_str_span c-str-span C-STR-SPAN)
    cfc_fetch_dep(c_cdd       cdd_c           cdd-c           SamuelMarks/cdd-c           CDD-C C_CDD)
    if(_CFC_IS_DOS AND TARGET c_cdd_transform AND DEFINED cdd_c_SOURCE_DIR)
        target_sources(c_cdd_transform PRIVATE
            "${cdd_c_SOURCE_DIR}/src/json_dom.c"
            "${cdd_c_SOURCE_DIR}/src/tests/mocks/g_fail_io_after.c"
            "${cdd_c_SOURCE_DIR}/src/classes/parse/cdd_serde.c"
            "${cdd_c_SOURCE_DIR}/src/classes/parse/cdd_serde_lexer.c"
            "${cdd_c_SOURCE_DIR}/src/classes/parse/cdd_serde_container.c"
            "${cdd_c_SOURCE_DIR}/src/classes/parse/cdd_serde_field.c"
            "${cdd_c_SOURCE_DIR}/src/classes/parse/code2schema_names.c"
            "${cdd_c_SOURCE_DIR}/src/classes/parse/code2schema_utils.c"
            "${cdd_c_SOURCE_DIR}/src/classes/emit/enum.c"
            "${cdd_c_SOURCE_DIR}/src/classes/emit/struct_fields.c"
            "${cdd_c_SOURCE_DIR}/src/classes/emit/struct_reflect_emit.c"
            "${cdd_c_SOURCE_DIR}/src/classes/emit/struct_reflect_access.c"
            "${cdd_c_SOURCE_DIR}/src/classes/emit/struct_reflect_registry.c"
            "${cdd_c_SOURCE_DIR}/src/classes/emit/struct_reflect_validate.c"
            "${cdd_c_SOURCE_DIR}/src/classes/emit/struct_reflect_lifecycle.c"
            "${cdd_c_SOURCE_DIR}/src/classes/emit/struct_reflect_json.c"
        )
    endif()
endif()
if(_CFC_STATIC_CAH_IN_DLL AND NOT TARGET c-abstract-http)
    set(_cfc_saved_bsl "${BUILD_SHARED_LIBS}")
    set(BUILD_SHARED_LIBS OFF)
    cfc_fetch_dep(c-abstract-http c-abstract-http c-abstract-http SamuelMarks/c-abstract-http C_ABSTRACT_HTTP)
    set(BUILD_SHARED_LIBS "${_cfc_saved_bsl}")
    unset(_cfc_saved_bsl)
else()
    cfc_fetch_dep(c-abstract-http c-abstract-http c-abstract-http SamuelMarks/c-abstract-http C_ABSTRACT_HTTP)
endif()
if(CFC_ENABLE_ROOM)
    cfc_bind_local_dep(parson parson)
    cfc_fetch_dep(c-orm       c-orm           c-orm           SamuelMarks/c-orm           C_ORM)
endif()

if(_cfc_had_build_testing)
    if(CFC_IS_TOP_LEVEL)
        set(BUILD_TESTING "${_cfc_saved_build_testing}" CACHE BOOL "Build c-frontend-core test suite" FORCE)
    else()
        set(BUILD_TESTING "${_cfc_saved_build_testing}")
    endif()
else()
    unset(BUILD_TESTING CACHE)
endif()

# Exclude upstream subproject CLI/fixture executables from ALL
foreach(_sub_exe cdd-c cdd-c-transform c_orm_standalone_fixtures c_orm_legacy_cdd_db)
    if(TARGET ${_sub_exe})
        set_property(TARGET ${_sub_exe} PROPERTY EXCLUDE_FROM_ALL TRUE)
    endif()
endforeach()

# Normalize dependency target properties & sanitize leaked interface warning flags
foreach(_dep_tgt cfs c_str_span c89stringutils greatest parson sqlite3 libcurl event c-abstract-http c_cdd c_cdd_transform c-orm c-orm-async)
    cfc_configure_dep_target(${_dep_tgt})
endforeach()

set(_cfc_strip_iface_extra -Wcast-qual)
if(EMSCRIPTEN)
    list(APPEND _cfc_strip_iface_extra -Wpedantic -pedantic)
endif()
foreach(_flag_tgt
    cfs_build_flags
    cah_build_flags cah_lib_flags
    c_cdd_internal_flags
    c_orm_build_flags c_orm_compiler_flags)
    if(TARGET ${_flag_tgt})
        cfc_strip_flags(${_flag_tgt} INTERFACE_COMPILE_OPTIONS ${_cfc_strip_iface_extra})
    endif()
endforeach()
# Prevent transitive public interface flag targets from leaking C-only warning flags into C++/ObjC consumers
foreach(_pub_iface_flag_tgt c_str_span_compiler_flags c_cdd_compiler_flags cdd_c_compiler_flags)
    if(TARGET ${_pub_iface_flag_tgt})
        set_property(TARGET ${_pub_iface_flag_tgt} PROPERTY INTERFACE_COMPILE_OPTIONS "")
        set_property(TARGET ${_pub_iface_flag_tgt} PROPERTY INTERFACE_LINK_OPTIONS "")
    endif()
endforeach()
if(APPLE)
    foreach(_apple_flag_tgt cah_build_flags cah_lib_flags)
        if(TARGET ${_apple_flag_tgt})
            cfc_strip_flags(${_apple_flag_tgt} INTERFACE_COMPILE_OPTIONS -pedantic -Wpedantic -Wundef)
        endif()
    endforeach()
endif()

# ==============================================================================
# 5. Subdirectories & Packaging
# ==============================================================================
add_subdirectory(src)

include(cmake/cfc_packaging.cmake)
cfc_configure_packaging()

if(_CFC_ENABLE_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()
