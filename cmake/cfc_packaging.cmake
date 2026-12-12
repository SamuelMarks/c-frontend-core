include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

function(cfc_configure_packaging)
    if(NOT CFC_INSTALL)
        return()
    endif()

    set(_CFC_CMAKE_CONFIG_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/cfc")
    set(_CFC_NEEDS_THREADS_DEPENDENCY FALSE)
    if(TARGET Threads::Threads AND NOT BUILD_SHARED_LIBS)
        set(_CFC_NEEDS_THREADS_DEPENDENCY TRUE)
    endif()

    set(_cfc_export_targets c-frontend-core)
    foreach(_dep_tgt cfs c_str_span c89stringutils c-abstract-http c_cdd c-orm c-orm-async sqlite3)
        if(TARGET ${_dep_tgt})
            get_target_property(_is_imp ${_dep_tgt} IMPORTED)
            if(NOT _is_imp)
                list(APPEND _cfc_export_targets ${_dep_tgt})
            endif()
        endif()
    endforeach()

    install(TARGETS ${_cfc_export_targets}
        EXPORT cfc-targets
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    )

    install(DIRECTORY "${CMAKE_SOURCE_DIR}/include/cfc"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    )

    install(EXPORT cfc-targets
        FILE cfc-targets.cmake
        NAMESPACE cfc::
        DESTINATION "${_CFC_CMAKE_CONFIG_DESTINATION}"
    )

    configure_package_config_file(
        "${CMAKE_SOURCE_DIR}/cmake/cfcConfig.cmake.in"
        "${CMAKE_BINARY_DIR}/cfcConfig.cmake"
        INSTALL_DESTINATION "${_CFC_CMAKE_CONFIG_DESTINATION}"
    )

    write_basic_package_version_file(
        "${CMAKE_BINARY_DIR}/cfcConfigVersion.cmake"
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMajorVersion
    )

    install(FILES
        "${CMAKE_BINARY_DIR}/cfcConfig.cmake"
        "${CMAKE_BINARY_DIR}/cfcConfigVersion.cmake"
        DESTINATION "${_CFC_CMAKE_CONFIG_DESTINATION}"
    )
endfunction()
