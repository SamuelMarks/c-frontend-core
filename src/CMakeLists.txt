set(CFC_SOURCES
    error.c
    memory.c
    arena.c
    string_safe.c
    sync.c
)

if(CFC_ENABLE_SIGNALS)
    list(APPEND CFC_SOURCES
        signals.c
        state_registry.c
    )
endif()

if(CFC_ENABLE_ROUTER)
    list(APPEND CFC_SOURCES
        router_match.c
        router_stack.c
        router_wasm.c
        predictive_back.c
    )
endif()

if(CFC_ENABLE_ROOM AND TARGET c-orm)
    list(APPEND CFC_SOURCES
        room_db.c
        room_invalidation.c
        room_dao.c
        room_sync_json.c
        room_sync.c
        room_sync_realtime.c
    )
endif()

if(CFC_ENABLE_DATA_SOURCE)
    list(APPEND CFC_SOURCES
        data_source.c
    )
    if(CFC_ENABLE_ROOM AND TARGET c-orm)
        list(APPEND CFC_SOURCES
            room_paging.c
        )
    endif()
endif()

if(CFC_ENABLE_FORMS)
    list(APPEND CFC_SOURCES
        form_validators.c
        form_control.c
        form_group.c
        form_wizard.c
    )
endif()

if(CFC_ENABLE_PREFERENCES)
    list(APPEND CFC_SOURCES
        preferences.c
        preferences_crypto.c
    )
endif()

if(CFC_ENABLE_I18N)
    list(APPEND CFC_SOURCES
        i18n.c
        i18n_format.c
    )
endif()

add_library(c-frontend-core ${CFC_SOURCES})
add_library(cfc::cfc ALIAS c-frontend-core)

if(NOT CFC_ENABLE_SIGNALS)
    target_compile_definitions(c-frontend-core PUBLIC CFC_NO_SIGNALS=1)
endif()

if(NOT CFC_ENABLE_ROUTER)
    target_compile_definitions(c-frontend-core PUBLIC CFC_NO_ROUTER=1)
endif()

if(NOT (CFC_ENABLE_ROOM AND TARGET c-orm))
    target_compile_definitions(c-frontend-core PUBLIC CFC_NO_ROOM=1)
endif()

if(NOT CFC_ENABLE_DATA_SOURCE)
    target_compile_definitions(c-frontend-core PUBLIC CFC_NO_DATA_SOURCE=1)
endif()

if(NOT CFC_ENABLE_FORMS)
    target_compile_definitions(c-frontend-core PUBLIC CFC_NO_FORMS=1)
endif()

if(NOT CFC_ENABLE_PREFERENCES)
    target_compile_definitions(c-frontend-core PUBLIC CFC_NO_PREFERENCES=1)
endif()

if(NOT CFC_ENABLE_I18N)
    target_compile_definitions(c-frontend-core PUBLIC CFC_NO_I18N=1)
endif()

target_include_directories(c-frontend-core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

if(_CFC_STATIC_CAH_IN_DLL)
    target_link_libraries(c-frontend-core
        PUBLIC
            cfs
            c89stringutils
            c_str_span
        PRIVATE
            c-abstract-http
            $<BUILD_INTERFACE:cfc_build_flags>
    )
    target_include_directories(c-frontend-core PUBLIC
        $<TARGET_PROPERTY:c-abstract-http,INTERFACE_INCLUDE_DIRECTORIES>
    )
    target_compile_definitions(c-frontend-core PUBLIC
        $<TARGET_PROPERTY:c-abstract-http,INTERFACE_COMPILE_DEFINITIONS>
    )
    target_link_options(c-frontend-core PRIVATE
        "/EXPORT:http_client_init"
        "/EXPORT:http_client_free"
        "/EXPORT:http_response_init"
        "/EXPORT:http_response_free"
        "/EXPORT:http_headers_add"
        "/EXPORT:http_headers_get"
    )
else()
    target_link_libraries(c-frontend-core
        PUBLIC
            cfs
            c89stringutils
            c_str_span
            c-abstract-http
        PRIVATE
            $<BUILD_INTERFACE:cfc_build_flags>
    )
endif()

if(CFC_ENABLE_ROOM AND TARGET c-orm)
    target_link_libraries(c-frontend-core PUBLIC c-orm)
    target_compile_definitions(c-frontend-core PRIVATE CFC_HAS_ORM=1)
endif()

if(TARGET c_cdd)
    target_link_libraries(c-frontend-core PUBLIC c_cdd)
endif()

if(_CFC_SINGLE_THREADED)
    target_compile_definitions(c-frontend-core PUBLIC CFC_SINGLE_THREADED=1)
elseif(TARGET Threads::Threads)
    target_link_libraries(c-frontend-core PUBLIC Threads::Threads)
endif()

if(_CFC_ENABLE_TESTING)
    target_compile_definitions(c-frontend-core PUBLIC CFC_TESTING=1)
endif()

if(TARGET cfc_coverage_flags)
    target_link_libraries(c-frontend-core PUBLIC $<BUILD_INTERFACE:cfc_coverage_flags>)
endif()

if(BUILD_SHARED_LIBS)
    target_compile_definitions(c-frontend-core
        PRIVATE CFC_EXPORTS=1
        PUBLIC CFC_BUILD_SHARED=1
    )
    set_target_properties(c-frontend-core PROPERTIES
        C_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        VERSION ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR}
    )
endif()

set_target_properties(c-frontend-core PROPERTIES
    C_STANDARD 90
    C_STANDARD_REQUIRED ON
    INTERPROCEDURAL_OPTIMIZATION ${_CFC_IPO_SUPPORTED}
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
)
if(EMSCRIPTEN)
    set_target_properties(c-frontend-core PROPERTIES C_EXTENSIONS ON)
else()
    set_target_properties(c-frontend-core PROPERTIES C_EXTENSIONS OFF)
endif()
if(_CFC_IS_MSVC_FRONTEND AND NOT _CFC_MSVC_RUNTIME_LIBRARY STREQUAL "")
    set_target_properties(c-frontend-core PROPERTIES
        MSVC_RUNTIME_LIBRARY "${_CFC_MSVC_RUNTIME_LIBRARY}"
    )
endif()
