# Application sources, GResources and the backend object library shared
# with the headless test.

configure_file(fr-config.h.in "${CMAKE_CURRENT_BINARY_DIR}/fr-config.h" @ONLY)

# Backend (libarchive wrapper): compiled once, linked into the app and
# into tests/test-archive. No GTK dependency by design.
add_library(archimedes_backend OBJECT
  fr-archive.c
  fr-archive-file.c
  fr-xz-reader.c
  fr-zip-edit.c
)
if(ARCHIMEDES_LZMA_MT_ENABLED)
  target_compile_definitions(archimedes_backend PRIVATE HAVE_LZMA_MT=1)
  target_link_libraries(archimedes_backend PUBLIC PkgConfig::LZMA)
endif()
# Large-file support on 32-bit targets (meson adds this by default).
target_compile_definitions(archimedes_backend PUBLIC _FILE_OFFSET_BITS=64)
target_include_directories(archimedes_backend PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_BINARY_DIR}"
)
# archimedes_zlibng must come before libarchive: see cmake/ZlibNg.cmake.
target_link_libraries(archimedes_backend PUBLIC
  PkgConfig::GLIB
  archimedes_zlibng
  PkgConfig::LIBARCHIVE
  PkgConfig::ZLIB
  project_arch_options
  project_opt_options
)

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
)
target_link_libraries(archimedes PRIVATE
  archimedes_backend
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
