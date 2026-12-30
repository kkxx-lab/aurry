# ============================================================================
# AurryDuckDBStatic.cmake
# Links DuckDB 2.0.1 statically (plus built-in offline extensions) when
# AURRY_STATIC_DUCKDB=ON and TARGET duckdb_static exists, eliminating any
# runtime libduckdb.dylib / .so / .dll dependency across platforms.
# ============================================================================

function(aurry_link_duckdb target_name)
    if(AURRY_STATIC_DUCKDB AND TARGET duckdb_static)
        message(STATUS "Aurry: Linking DuckDB STATICALLY (duckdb_static + built-in offline extensions)")

        set(_aurry_duckdb_static_libs duckdb_static)

        # Bundled third-party static archives exported alongside duckdb_static
        foreach(_dep IN ITEMS
            duckdb_fastpforlib
            duckdb_fmt
            duckdb_fsst
            duckdb_hyperloglog
            duckdb_mbedtls
            duckdb_duckdb_miniz
            duckdb_re2
            duckdb_skiplistlib
            duckdb_utf8proc
            duckdb_duckdb_yyjson
            duckdb_duckdb_zstd
        )
            if(TARGET ${_dep})
                list(APPEND _aurry_duckdb_static_libs ${_dep})
            endif()
        endforeach()

        # Built-in 100% offline DuckDB extensions (strictly excluding httplib / network loaders)
        set(_aurry_ext_decls "")
        set(_aurry_ext_regs "")
        set(_aurry_registered_exts "")

        foreach(_ext IN ITEMS parquet json icu core_functions autocomplete)
            set(_ext_target "${_ext}_extension")
            if(TARGET ${_ext_target})
                list(APPEND _aurry_duckdb_static_libs ${_ext_target})
                list(APPEND _aurry_registered_exts ${_ext})
                string(APPEND _aurry_ext_decls
                    "int32_t duckdb_extension_${_ext}_describe(duckdb_extension_descriptor* descriptor);\n")
                string(APPEND _aurry_ext_regs
                    "        (void)duckdb_register_static_extension(&duckdb_extension_${_ext}_describe);\n")
            endif()
        endforeach()

        # Platform system libraries required by static DuckDB
        set(_aurry_duckdb_sys_libs "")
        if(WIN32)
            list(APPEND _aurry_duckdb_sys_libs ws2_32 rstrtmgr bcrypt advapi32)
        elseif(UNIX AND NOT APPLE)
            list(APPEND _aurry_duckdb_sys_libs ${CMAKE_DL_LIBS})
        endif()

        if(WIN32)
            target_compile_definitions(${target_name} PRIVATE DUCKDB_STATIC_BUILD)
        endif()

        if(_aurry_registered_exts)
            message(STATUS "Aurry: Static DuckDB offline extensions enabled: ${_aurry_registered_exts}")

            set(AURRY_DUCKDB_STATIC_EXT_DECLS "${_aurry_ext_decls}")
            set(AURRY_DUCKDB_STATIC_EXT_REGISTRATIONS "${_aurry_ext_regs}")
            set(_autoreg_src "${CMAKE_BINARY_DIR}/generated/duckdb_static_extensions_autoregister.cpp")
            configure_file(
                "${CMAKE_SOURCE_DIR}/cmake/duckdb_static_extensions_autoregister.cpp.in"
                "${_autoreg_src}"
                @ONLY
            )

            add_library(aurry_duckdb_static_ext_reg STATIC "${_autoreg_src}")
            target_include_directories(aurry_duckdb_static_ext_reg PRIVATE ${DuckDB_INCLUDE_DIRS})
            target_link_libraries(aurry_duckdb_static_ext_reg
                PRIVATE aurry_build_options
                PUBLIC ${_aurry_duckdb_static_libs} ${_aurry_duckdb_sys_libs}
            )
            if(WIN32)
                target_compile_definitions(aurry_duckdb_static_ext_reg PRIVATE DUCKDB_STATIC_BUILD)
            endif()

            # WHOLE_ARCHIVE guarantees the tiny 1-TU autoregister constructor is never
            # dead-stripped by AppleClang/GCC/Clang/MSVC linkers while allowing normal
            # dead-code stripping across libduckdb_static.a itself.
            target_link_libraries(${target_name}
                PRIVATE $<LINK_LIBRARY:WHOLE_ARCHIVE,aurry_duckdb_static_ext_reg>
            )
        else()
            target_link_libraries(${target_name}
                PRIVATE ${_aurry_duckdb_static_libs} ${_aurry_duckdb_sys_libs}
            )
        endif()
    else()
        if(AURRY_STATIC_DUCKDB)
            message(WARNING "Aurry: AURRY_STATIC_DUCKDB=ON requested, but TARGET duckdb_static was not found; falling back to shared duckdb.")
        else()
            message(STATUS "Aurry: Linking DuckDB dynamically (AURRY_STATIC_DUCKDB=OFF)")
        endif()
        target_link_libraries(${target_name} PRIVATE duckdb)
    endif()
endfunction()
