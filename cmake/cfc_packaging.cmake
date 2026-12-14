include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

function(cfc_configure_packaging)
    if(NOT CFC_INSTALL)
        return()
    endif()

    set(_CFC_CMAKE_CONFIG_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/cfc")
    set(_CFC_NEEDS_THREADS_DEPENDENCY FALSE)
    if(TARGET Threads::Threads AND NOT _CFC_SINGLE_THREADED)
        set(_CFC_NEEDS_THREADS_DEPENDENCY TRUE)
    endif()

    set(_CFC_NEEDS_SQLITE3_DEPENDENCY FALSE)
    if(TARGET c-orm)
        get_target_property(_cfc_orm_libs c-orm LINK_LIBRARIES)
        if(_cfc_orm_libs MATCHES "SQLite3?::SQLite3")
            set(_CFC_NEEDS_SQLITE3_DEPENDENCY TRUE)
        endif()
    endif()

    set(_CFC_NEEDS_CURL_DEPENDENCY FALSE)
    if(TARGET c-abstract-http)
        get_target_property(_cfc_cah_libs c-abstract-http LINK_LIBRARIES)
        if(_cfc_cah_libs MATCHES "CURL::libcurl")
            set(_CFC_NEEDS_CURL_DEPENDENCY TRUE)
        endif()
    endif()

    set(_CFC_NEEDS_OPENSSL_DEPENDENCY FALSE)
    if(TARGET c_cdd)
        get_target_property(_cfc_cdd_real c_cdd ALIASED_TARGET)
        if(NOT _cfc_cdd_real)
            set(_cfc_cdd_real c_cdd)
        endif()
        get_target_property(_cfc_cdd_libs "${_cfc_cdd_real}" LINK_LIBRARIES)
        if(_cfc_cdd_libs MATCHES "OpenSSL::")
            set(_CFC_NEEDS_OPENSSL_DEPENDENCY TRUE)
        endif()
    endif()

    set(_cfc_export_targets c-frontend-core)
    foreach(_dep_tgt
        cfs
        c_str_span c_str_span_compiler_flags
        c89stringutils c89stringutils_compiler_flags
        c-abstract-http
        c_cdd c_cdd_transform c_cdd_compiler_flags
        c-orm c-orm-async
        sqlite3 libcurl event)
        if(TARGET ${_dep_tgt})
            get_target_property(_real_tgt ${_dep_tgt} ALIASED_TARGET)
            if(NOT _real_tgt)
                set(_real_tgt "${_dep_tgt}")
            endif()
            get_target_property(_is_imp ${_real_tgt} IMPORTED)
            if(NOT _is_imp)
                list(APPEND _cfc_export_targets "${_real_tgt}")
            endif()
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _cfc_export_targets)

    install(TARGETS ${_cfc_export_targets}
        EXPORT cfc-targets
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
        PUBLIC_HEADER DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    )

    install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/cfc"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    )

    foreach(_fc_pkg cfs c-abstract-http cdd_c c-orm c89stringutils c_str_span)
        FetchContent_GetProperties(${_fc_pkg})
    endforeach()

    foreach(_dep_inc_var cfs_SOURCE_DIR c-abstract-http_SOURCE_DIR cdd_c_SOURCE_DIR c-orm_SOURCE_DIR)
        if(DEFINED ${_dep_inc_var} AND EXISTS "${${_dep_inc_var}}/include")
            install(DIRECTORY "${${_dep_inc_var}}/include/"
                DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
                FILES_MATCHING PATTERN "*.h"
            )
        endif()
    endforeach()

    if(DEFINED cdd_c_BINARY_DIR)
        foreach(_cdd_gen_hdr "${cdd_c_BINARY_DIR}/src/c_cdd_export.h" "${cdd_c_BINARY_DIR}/src/c_cddConfig.h")
            if(EXISTS "${_cdd_gen_hdr}")
                install(FILES "${_cdd_gen_hdr}" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
            endif()
        endforeach()
    endif()

    foreach(_flat_dep c_str_span c89stringutils)
        if(TARGET ${_flat_dep})
            if(DEFINED ${_flat_dep}_SOURCE_DIR AND EXISTS "${${_flat_dep}_SOURCE_DIR}/${_flat_dep}")
                install(DIRECTORY "${${_flat_dep}_SOURCE_DIR}/${_flat_dep}/"
                    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
                    FILES_MATCHING PATTERN "*.h"
                    PATTERN "tests" EXCLUDE
                )
            endif()
            foreach(_flat_gen_hdr
                "${${_flat_dep}_BINARY_DIR}/${_flat_dep}Config.h"
                "${${_flat_dep}_BINARY_DIR}/${_flat_dep}_export.h"
                "${${_flat_dep}_BINARY_DIR}/${_flat_dep}/${_flat_dep}_export.h")
                if(DEFINED ${_flat_dep}_BINARY_DIR AND EXISTS "${_flat_gen_hdr}")
                    install(FILES "${_flat_gen_hdr}"
                        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
                    )
                endif()
            endforeach()
        endif()
    endforeach()

    install(EXPORT cfc-targets
        FILE cfc-targets.cmake
        NAMESPACE cfc::
        DESTINATION "${_CFC_CMAKE_CONFIG_DESTINATION}"
    )

    configure_package_config_file(
        "${PROJECT_SOURCE_DIR}/cmake/cfcConfig.cmake.in"
        "${PROJECT_BINARY_DIR}/cfcConfig.cmake"
        INSTALL_DESTINATION "${_CFC_CMAKE_CONFIG_DESTINATION}"
    )

    write_basic_package_version_file(
        "${PROJECT_BINARY_DIR}/cfcConfigVersion.cmake"
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMajorVersion
    )

    install(FILES
        "${PROJECT_BINARY_DIR}/cfcConfig.cmake"
        "${PROJECT_BINARY_DIR}/cfcConfigVersion.cmake"
        DESTINATION "${_CFC_CMAKE_CONFIG_DESTINATION}"
    )
endfunction()
