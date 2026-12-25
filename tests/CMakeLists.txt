# Backend roundtrip test: no GUI involved, links the archive object
# library directly so it also runs headless in CI (ctest).

add_executable(test-archive test-archive.c)
target_link_libraries(test-archive PRIVATE archimedes_backend)
if(ARCHIMEDES_LZMA_MT_ENABLED)
  # The xz checks build their multi-block fixture with liblzma itself.
  target_compile_definitions(test-archive PRIVATE HAVE_LZMA_MT=1)
  target_link_libraries(test-archive PRIVATE PkgConfig::LZMA)
endif()

add_test(NAME archive-roundtrip COMMAND test-archive)
set_tests_properties(archive-roundtrip PROPERTIES TIMEOUT 120)
if(ARCHIMEDES_SANITIZERS_ENABLED)
  # The test is LeakSanitizer-clean (Iteration C): a leak fails it.
  set_tests_properties(archive-roundtrip PROPERTIES
    ENVIRONMENT "ASAN_OPTIONS=detect_leaks=1:fast_unwind_on_malloc=0;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1")
endif()

# Timing harness (not a test): bench-extract ARCHIVE DEST [REPEAT]
add_executable(bench-extract EXCLUDE_FROM_ALL bench-extract.c)
target_link_libraries(bench-extract PRIVATE archimedes_backend)
# Edit harness (not a test): bench-zip-edit add|delete|rename ARCHIVE ...
add_executable(bench-zip-edit EXCLUDE_FROM_ALL bench-zip-edit.c)
target_link_libraries(bench-zip-edit PRIVATE archimedes_backend)
