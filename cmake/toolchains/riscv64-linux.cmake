# Toolchain: RISC-V 64-bit, rv64gc / lp64d (Debian "riscv64").
#   SYSROOT=/srv/sysroots/riscv64 cmake --preset riscv-release
include("${CMAKE_CURRENT_LIST_DIR}/linux-cross-common.cmake")
archimedes_cross_setup(
  ARCH       riscv
  PROCESSOR  riscv64
  TRIPLE     riscv64-linux-gnu
  COMPILERS  @TRIPLE@-gcc riscv64-linux-gnu-gcc riscv64-unknown-linux-gnu-gcc clang
  LIBDIRS    lib/riscv64-linux-gnu lib64/lp64d lib64 lib
)
