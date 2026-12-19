function(cfc_add_test test_name test_src)
    add_executable(${test_name} ${test_src} test_oom_common.c ${ARGN})
    cfc_configure_target(${test_name})
    target_link_libraries(${test_name} PRIVATE cfc::cfc greatest::greatest)
    if(_CFC_SINGLE_THREADED)
        target_compile_definitions(${test_name} PRIVATE GREATEST_SINGLE_THREADED=1)
    else()
        target_compile_definitions(${test_name} PRIVATE GREATEST_MULTI_THREADED=1)
    endif()
    if(NOT _CFC_IS_DOS)
        target_compile_definitions(${test_name} PRIVATE GREATEST_OOM_TRACK_SLOTS=2048)
    endif()
    add_test(NAME ${test_name} COMMAND ${test_name})
endfunction()

cfc_add_test(test_foundation test_foundation.c)

if(CFC_ENABLE_SIGNALS)
    cfc_add_test(test_signals test_signals.c test_signals_faults.c)
endif()

if(CFC_ENABLE_ROUTER)
    cfc_add_test(test_router test_router.c test_router_faults.c)
endif()

if(CFC_ENABLE_ROOM AND TARGET c-orm)
    cfc_add_test(test_room_core test_room_core.c test_room_core_faults.c)
    cfc_add_test(test_room_sync
        test_room_sync.c
        test_room_sync_protocol.c
        test_room_sync_faults.c
        test_room_sync_branches.c
    )
endif()

if(CFC_ENABLE_DATA_SOURCE)
    cfc_add_test(test_data_source_paging test_data_source_paging.c)
endif()

if(CFC_ENABLE_FORMS)
    cfc_add_test(test_forms test_forms.c test_forms_faults.c)
endif()

if(CFC_ENABLE_PREFERENCES)
    cfc_add_test(test_preferences test_preferences.c test_preferences_faults.c)
endif()

if(CFC_ENABLE_I18N)
    cfc_add_test(test_i18n test_i18n.c)
endif()
