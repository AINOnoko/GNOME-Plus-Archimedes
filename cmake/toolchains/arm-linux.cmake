# Toolchain: 32-bit ARMv7-A, hard-float, NEON (Debian "armhf").
#   SYSROOT=/srv/sysroots/armhf cmake --preset arm-release
include("${CMAKE_CURRENT_LIST_DIR}/linux-cross-common.cmake")
archimedes_cross_setup(
  ARCH       arm
  PROCESSOR  armv7l
  TRIPLE     arm-linux-gnueabihf
  COMPILERS  @TRIPLE@-gcc arm-linux-gnueabihf-gcc armv7l-linux-gnueabihf-gcc clang
  LIBDIRS    lib/arm-linux-gnueabihf lib
)
