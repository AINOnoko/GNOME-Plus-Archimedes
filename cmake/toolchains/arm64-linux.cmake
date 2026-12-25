# Toolchain: AArch64 / ARMv8-A (Debian "arm64").
#   SYSROOT=/srv/sysroots/arm64 cmake --preset arm64-release
include("${CMAKE_CURRENT_LIST_DIR}/linux-cross-common.cmake")
archimedes_cross_setup(
  ARCH       arm64
  PROCESSOR  aarch64
  TRIPLE     aarch64-linux-gnu
  COMPILERS  @TRIPLE@-gcc aarch64-linux-gnu-gcc clang
  LIBDIRS    lib/aarch64-linux-gnu lib64 lib
)
