# Backend roundtrip test: no GUI involved, links the archive object
# library directly so it also runs headless in CI (ctest).

add_executable(test-archive test-archive.c)
target_link_libraries(test-archive PRIVATE archimedes_backend)

add_test(NAME archive-roundtrip COMMAND test-archive)
set_tests_properties(archive-roundtrip PROPERTIES TIMEOUT 120)
if(ARCHIMEDES_SANITIZERS_ENABLED)
  # GLib keeps a few one-time allocations alive on purpose; only real
  # memory errors should fail the test.
  set_tests_properties(archive-roundtrip PROPERTIES
    ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1")
endif()

# Timing harness (not a test): bench-extract ARCHIVE DEST [REPEAT]
add_executable(bench-extract EXCLUDE_FROM_ALL bench-extract.c)
target_link_libraries(bench-extract PRIVATE archimedes_backend)
