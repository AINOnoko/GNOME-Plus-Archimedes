# Backend roundtrip test: no GUI involved, links the archive
# sources directly so it also runs headless in CI.
test_archive = executable('test-archive',
  files('test-archive.c',
        '../src/fr-archive.c',
        '../src/fr-archive-file.c',
        '../src/fr-xz-reader.c',
        '../src/fr-zip-edit.c'),
  include_directories : include_directories('../src'),
  dependencies : [
    glib_dep,
    gio_dep,
    gobject_dep,
    libarchive_dep,
    zlib_dep,
    lzma_dep,
  ],
)

test('archive-roundtrip', test_archive,
  timeout : 120,
)
