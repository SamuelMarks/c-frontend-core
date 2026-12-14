function(cfc_add_test test_name test_src)
    add_executable(${test_name} ${test_src})
    cfc_configure_target(${test_name})
    target_link_libraries(${test_name} PRIVATE cfc::cfc greatest)
    add_test(NAME ${test_name} COMMAND ${test_name})
endfunction()

cfc_add_test(test_foundation test_foundation.c)

if(CFC_ENABLE_SIGNALS)
    cfc_add_test(test_signals test_signals.c)
endif()

if(CFC_ENABLE_ROUTER)
    cfc_add_test(test_router test_router.c)
endif()

if(CFC_ENABLE_ROOM AND TARGET c-orm)
    cfc_add_test(test_room_core test_room_core.c)
    cfc_add_test(test_room_sync test_room_sync.c)
endif()

if(CFC_ENABLE_DATA_SOURCE)
    cfc_add_test(test_data_source_paging test_data_source_paging.c)
endif()

if(CFC_ENABLE_FORMS)
    cfc_add_test(test_forms test_forms.c)
endif()

if(CFC_ENABLE_PREFERENCES)
    cfc_add_test(test_preferences test_preferences.c)
endif()

if(CFC_ENABLE_I18N)
    cfc_add_test(test_i18n test_i18n.c)
endif()
