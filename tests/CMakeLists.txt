function(cfc_add_test test_name test_src)
    add_executable(${test_name} ${test_src})
    target_link_libraries(${test_name} PRIVATE
        c-frontend-core
        greatest
        $<BUILD_INTERFACE:cfc_build_flags>
    )
    if(TARGET cfc_coverage_flags)
        target_link_options(${test_name} PRIVATE "--coverage")
    endif()
    set_target_properties(${test_name} PROPERTIES
        C_STANDARD 90
        C_STANDARD_REQUIRED ON
        INTERPROCEDURAL_OPTIMIZATION ${_CFC_IPO_SUPPORTED}
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    if(EMSCRIPTEN)
        set_target_properties(${test_name} PROPERTIES C_EXTENSIONS ON)
        target_link_options(${test_name} PRIVATE "-sSTACK_SIZE=1048576")
    else()
        set_target_properties(${test_name} PROPERTIES C_EXTENSIONS OFF)
    endif()
    if(_CFC_IS_MSVC_FRONTEND AND NOT _CFC_MSVC_RUNTIME_LIBRARY STREQUAL "")
        set_target_properties(${test_name} PROPERTIES
            MSVC_RUNTIME_LIBRARY "${_CFC_MSVC_RUNTIME_LIBRARY}"
        )
    endif()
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
