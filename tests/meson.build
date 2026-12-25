# Backend roundtrip test: no GUI involved, links archimedes-core so it
# also runs headless in CI.
test_archive = executable('test-archive',
  files('test-archive.c'),
  dependencies : [archimedes_core_dep],
)

test('archive-roundtrip', test_archive,
  timeout : 120,
)

# End-to-end: the real binary in headless mode (no display needed).
test('cli-self-test', archimedes_exe,
  args : ['--self-test'],
  timeout : 180,
)

# Timing harnesses (not tests).
executable('bench-extract', files('bench-extract.c'),
  dependencies : [archimedes_core_dep],
  build_by_default : false,
)
executable('bench-zip-edit', files('bench-zip-edit.c'),
  dependencies : [archimedes_core_dep],
  build_by_default : false,
)
