# Backend roundtrip test: no GUI involved, links archimedes-core
# directly so it also runs headless in CI (ctest). HAVE_LZMA_MT and
# liblzma (for the multi-block fixture) come with the library.

add_executable(test-archive test-archive.c)
target_link_libraries(test-archive PRIVATE archimedes-core)

add_test(NAME archive-roundtrip COMMAND test-archive)
set_tests_properties(archive-roundtrip PROPERTIES TIMEOUT 120)
if(ARCHIMEDES_SANITIZERS_ENABLED)
  # The test is LeakSanitizer-clean (Iteration C): a leak fails it.
  set_tests_properties(archive-roundtrip PROPERTIES
    ENVIRONMENT "ASAN_OPTIONS=detect_leaks=1:fast_unwind_on_malloc=0;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1")
endif()

# Timing harness (not a test): bench-extract ARCHIVE DEST [REPEAT]
add_executable(bench-extract EXCLUDE_FROM_ALL bench-extract.c)
target_link_libraries(bench-extract PRIVATE archimedes-core)
# Edit harness (not a test): bench-zip-edit add|delete|rename ARCHIVE ...
add_executable(bench-zip-edit EXCLUDE_FROM_ALL bench-zip-edit.c)
target_link_libraries(bench-zip-edit PRIVATE archimedes-core)
