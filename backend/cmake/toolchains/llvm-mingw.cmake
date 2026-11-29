# Cross-compiles the Windows launcher with llvm-mingw (clang, lld, libc++, MinGW-w64), installed into .toolchain/ by
# scripts/toolchain.py. clang rather than GCC because only clang writes CodeView, so the launcher ships a .pdb.
# One folder per host, so a dual-boot checkout keeps both builds.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

if(CMAKE_HOST_WIN32)
    set(LLVM_MINGW_HOST "windows")
    set(LLVM_MINGW_EXE ".exe")
else()
    set(LLVM_MINGW_HOST "linux")
    set(LLVM_MINGW_EXE "")
endif()
get_filename_component(LLVM_MINGW_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../.toolchain/llvm-mingw-${LLVM_MINGW_HOST}" ABSOLUTE)
if(NOT EXISTS "${LLVM_MINGW_ROOT}/bin")
    message(FATAL_ERROR "llvm-mingw not found at ${LLVM_MINGW_ROOT}; run scripts/toolchain.py or the bootstrap for this platform")
endif()
set(LLVM_MINGW_PREFIX "${LLVM_MINGW_ROOT}/bin/x86_64-w64-mingw32-")

set(CMAKE_C_COMPILER "${LLVM_MINGW_PREFIX}clang${LLVM_MINGW_EXE}")
set(CMAKE_CXX_COMPILER "${LLVM_MINGW_PREFIX}clang++${LLVM_MINGW_EXE}")
set(CMAKE_RC_COMPILER "${LLVM_MINGW_PREFIX}windres${LLVM_MINGW_EXE}")
set(CMAKE_AR "${LLVM_MINGW_PREFIX}ar${LLVM_MINGW_EXE}")
set(CMAKE_RANLIB "${LLVM_MINGW_PREFIX}ranlib${LLVM_MINGW_EXE}")

# On a case-sensitive host, includes like <ShlObj.h> resolve through symlinks made by scripts/toolchain.py. Never on Windows,
# where a dual-boot checkout's Linux symlinks would shadow the real headers.
get_filename_component(MINGW_CASE_INCLUDE_DIR "${LLVM_MINGW_ROOT}/../case-include" ABSOLUTE)
if(NOT CMAKE_HOST_WIN32 AND EXISTS "${MINGW_CASE_INCLUDE_DIR}")
    set(CMAKE_C_STANDARD_INCLUDE_DIRECTORIES "${MINGW_CASE_INCLUDE_DIR}")
    set(CMAKE_CXX_STANDARD_INCLUDE_DIRECTORIES "${MINGW_CASE_INCLUDE_DIR}")
    set(CMAKE_RC_FLAGS_INIT "-I${MINGW_CASE_INCLUDE_DIR}")
endif()

# Function and data sections let the linker drop unused code. CodeView is what the .pdb carries.
set(CMAKE_C_FLAGS_INIT "-gcodeview -ffunction-sections -fdata-sections")
set(CMAKE_CXX_FLAGS_INIT "-gcodeview -ffunction-sections -fdata-sections")

set(CMAKE_FIND_ROOT_PATH "${LLVM_MINGW_ROOT}/x86_64-w64-mingw32")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)

# The launcher is a single file, so the C++ runtime is linked in. --pdb= names the .pdb after the output, and -s leaves the
# exe itself without symbols, so the .pdb is the only place they live.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static -Wl,--pdb= -Wl,-s")
