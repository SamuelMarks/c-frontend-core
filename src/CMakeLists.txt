if(_CFC_IS_DOS)
    set(_cfc_lib_kind STATIC)
else()
    set(_cfc_lib_kind)
endif()

add_library(c-frontend-core ${_cfc_lib_kind}
    error.c
    memory.c
    arena.c
    string_safe.c
    sync.c
)
add_library(cfc::cfc ALIAS c-frontend-core)
set_property(TARGET c-frontend-core PROPERTY EXPORT_NAME cfc)

cfc_configure_target(c-frontend-core)

function(cfc_target_subsystem enabled_var disable_macro)
    if(${enabled_var})
        target_sources(c-frontend-core PRIVATE ${ARGN})
    else()
        target_compile_definitions(c-frontend-core PUBLIC "${disable_macro}=1")
    endif()
endfunction()

set(_cfc_has_room FALSE)
if(CFC_ENABLE_ROOM AND TARGET c-orm)
    set(_cfc_has_room TRUE)
endif()

cfc_target_subsystem(CFC_ENABLE_SIGNALS     CFC_NO_SIGNALS     signals_graph.c signals.c state_registry.c)
cfc_target_subsystem(CFC_ENABLE_ROUTER      CFC_NO_ROUTER      router_match.c router_stack.c router_wasm.c predictive_back.c)
cfc_target_subsystem(_cfc_has_room          CFC_NO_ROOM        room_db.c room_invalidation.c room_dao.c room_sync_json.c room_sync_outbox.c room_sync_http.c room_sync.c room_sync_realtime.c)
cfc_target_subsystem(CFC_ENABLE_DATA_SOURCE CFC_NO_DATA_SOURCE data_source.c $<$<BOOL:${_cfc_has_room}>:room_paging.c>)
cfc_target_subsystem(CFC_ENABLE_FORMS       CFC_NO_FORMS       form_validators.c form_control.c form_group.c form_wizard.c)
cfc_target_subsystem(CFC_ENABLE_PREFERENCES CFC_NO_PREFERENCES preferences.c preferences_backends.c preferences_crypto.c)
cfc_target_subsystem(CFC_ENABLE_I18N        CFC_NO_I18N        i18n.c i18n_format.c)

target_include_directories(c-frontend-core PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_link_libraries(c-frontend-core
    PUBLIC
        cfs
    PRIVATE
        c89stringutils
)

if(_cfc_has_room)
    target_link_libraries(c-frontend-core PUBLIC c-orm)
    target_compile_definitions(c-frontend-core PRIVATE CFC_HAS_ORM=1)
endif()

if(TARGET c_cdd)
    get_target_property(_cfc_cdd_real c_cdd ALIASED_TARGET)
    if(_cfc_cdd_real)
        target_link_libraries(c-frontend-core PUBLIC "${_cfc_cdd_real}")
    else()
        target_link_libraries(c-frontend-core PUBLIC c_cdd)
    endif()
endif()

if(_CFC_SINGLE_THREADED)
    target_compile_definitions(c-frontend-core PUBLIC CFC_SINGLE_THREADED=1)
elseif(TARGET Threads::Threads)
    target_link_libraries(c-frontend-core PUBLIC Threads::Threads)
endif()

if(_CFC_ENABLE_TESTING)
    target_compile_definitions(c-frontend-core PUBLIC $<BUILD_INTERFACE:CFC_TESTING=1>)
endif()

if(_CFC_STATIC_CAH_IN_DLL)
    target_link_libraries(c-frontend-core PRIVATE c-abstract-http)
    target_include_directories(c-frontend-core SYSTEM PUBLIC
        $<TARGET_PROPERTY:c-abstract-http,INTERFACE_INCLUDE_DIRECTORIES>
    )
    target_compile_definitions(c-frontend-core PUBLIC
        $<TARGET_PROPERTY:c-abstract-http,INTERFACE_COMPILE_DEFINITIONS>
    )
    target_link_options(c-frontend-core PRIVATE
        /EXPORT:http_client_init
        /EXPORT:http_client_free
        /EXPORT:http_response_init
        /EXPORT:http_response_free
        /EXPORT:http_headers_add
        /EXPORT:http_headers_get
    )
else()
    target_link_libraries(c-frontend-core PUBLIC c-abstract-http)
endif()

get_target_property(_cfc_target_type c-frontend-core TYPE)
if(_cfc_target_type STREQUAL "SHARED_LIBRARY")
    target_compile_definitions(c-frontend-core
        PRIVATE CFC_EXPORTS=1
        PUBLIC  CFC_BUILD_SHARED=1
    )
    set_target_properties(c-frontend-core PROPERTIES
        VERSION   ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR}
    )
    if(NOT _CFC_IS_WATCOM AND NOT CMAKE_GENERATOR MATCHES "Visual Studio 8 2005")
        set_property(TARGET c-frontend-core PROPERTY C_VISIBILITY_PRESET hidden)
    endif()
endif()
