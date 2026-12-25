# Toolchain: MCST Elbrus (e2k), lcc or the MCST GCC port.
#
# Native build on Elbrus OS / Alt Linux e2k: lcc is the system compiler
# and no sysroot is needed:
#   cmake --preset e2k-release
# Cross build with an MCST cross kit (e.g. /opt/mcst/lcc-1.27.xx.e2k-v6.5.x):
#   CC=/opt/mcst/lcc-1.27.../bin/e2k-linux-gcc SYSROOT=/opt/mcst/lcc-1.27.../fs \
#   cmake --preset e2k-release
#
# CPU generation: -DARCHIMEDES_E2K_CPU=elbrus-v5 (default elbrus-v6; older
# generations are tried automatically when the compiler rejects it).
# Compiler flavour is detected (CMake >= 3.23 reports lcc as "LCC").
include("${CMAKE_CURRENT_LIST_DIR}/linux-cross-common.cmake")
archimedes_cross_setup(
  ARCH       e2k
  PROCESSOR  e2k
  TRIPLE     e2k-linux-gnu
  COMPILERS  lcc e2k-linux-gcc @TRIPLE@-gcc e2k-linux-lcc l-cc
  LIBDIRS    lib/e2k-linux-gnu lib64 lib
)
