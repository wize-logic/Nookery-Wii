# The wii preset's toolchain file: devkitPro's own Wii.cmake, from the first of
#   DEVKITPRO (the environment's, when it has devkitPPC in it),
#   ~/devkitpro-nookery (the locked install wii/tools/setup_toolchain.py makes),
#   /opt/devkitpro (devkitPro's installer's place).
# wii/cmake/Wii.cmake then compares it with wii/toolchain/wii.lock.json (wii/toolchain/README.md).
# (CMake reads this file again for each of its compiler checks: the same search gives the same answer.)

set(_nk_dkp "")
foreach(_c "$ENV{DEVKITPRO}" "$ENV{HOME}/devkitpro-nookery" "/opt/devkitpro")
    if(_c AND EXISTS "${_c}/devkitPPC/bin/powerpc-eabi-gcc" AND EXISTS "${_c}/cmake/Wii.cmake")
        set(_nk_dkp "${_c}")
        break()
    endif()
endforeach()
if(NOT _nk_dkp)
    message(FATAL_ERROR "devkitPro not found (DEVKITPRO, ~/devkitpro-nookery, /opt/devkitpro): "
                        "python3 wii/tools/setup_toolchain.py installs the locked one (wii/toolchain/README.md)")
endif()

get_filename_component(_nk_dkp "${_nk_dkp}" REALPATH)
set(ENV{DEVKITPRO} "${_nk_dkp}")
set(ENV{DEVKITPPC} "${_nk_dkp}/devkitPPC")
set(NOOKERY_DEVKITPRO "${_nk_dkp}")
include("${_nk_dkp}/cmake/Wii.cmake")
