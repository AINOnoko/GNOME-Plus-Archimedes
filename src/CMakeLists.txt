# Application sources, GResources and the archimedes-core static library
# shared with the headless tests.

configure_file(fr-config.h.in "${CMAKE_CURRENT_BINARY_DIR}/fr-config.h" @ONLY)

# archimedes-core: the non-GUI backend (libarchive wrapper, threaded xz
# reader, ZIP fast path) plus the built-in self-test and benchmark.
# Built once as a static library and linked into the app, the headless
# tests and the timing harnesses. No GTK dependency by design.
add_library(archimedes-core STATIC
  fr-archive.c
  fr-archive-file.c
  fr-xz-reader.c
  fr-zip-edit.c
  fr-workload.c
  fr-selftest.c
  fr-benchmark.c
)
set_target_properties(archimedes-core PROPERTIES OUTPUT_NAME archimedes-core)
if(ARCHIMEDES_LZMA_MT_ENABLED)
  # PUBLIC: consumers (the test fixture builder, the benchmark dialog)
  # look at the same macro.
  target_compile_definitions(archimedes-core PUBLIC HAVE_LZMA_MT=1)
  target_link_libraries(archimedes-core PUBLIC PkgConfig::LZMA)
endif()
# Large-file support on 32-bit targets (meson adds this by default).
target_compile_definitions(archimedes-core PUBLIC _FILE_OFFSET_BITS=64)
target_include_directories(archimedes-core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_BINARY_DIR}"
)
# archimedes_zlibng must come before libarchive: see cmake/ZlibNg.cmake.
target_link_libraries(archimedes-core PUBLIC
  PkgConfig::GLIB
  archimedes_zlibng
  PkgConfig::LIBARCHIVE
  PkgConfig::ZLIB
  project_arch_options
  project_opt_options
)
if(M_LIBRARY)
  target_link_libraries(archimedes-core PUBLIC "${M_LIBRARY}")
endif()
# Backwards-compatible alias for out-of-tree scripts.
add_library(archimedes_backend ALIAS archimedes-core)

archimedes_add_gresources(archimedes-resources
  XML archimedes.gresource.xml
  C_NAME fr
  SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(archimedes-resources PRIVATE PkgConfig::GLIB project_arch_options project_opt_options)

add_executable(archimedes
  fr-main.c
  fr-application.c
  fr-window.c
  fr-window-ops.c
  fr-dialogs.c
  fr-benchmark-dialog.c
)
target_link_libraries(archimedes PRIVATE
  archimedes-core
  archimedes-resources
  PkgConfig::GTK4
  PkgConfig::ADWAITA
  PkgConfig::GLIB
  archimedes_zlibng
  PkgConfig::LIBARCHIVE
  project_arch_options
  project_opt_options
)
if(M_LIBRARY)
  target_link_libraries(archimedes PRIVATE "${M_LIBRARY}")
endif()

install(TARGETS archimedes RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
