# GH Vita. Vita:    cmake -S . -B build-vita -DCMAKE_TOOLCHAIN_FILE=$VITASDK/share/vita.toolchain.cmake
#          desktop: cmake -S . -B build-pc   (an SDL2 test build of the same game, see src/plat_sdl.c)
cmake_minimum_required(VERSION 3.10)

if (DEFINED ENV{VITASDK} AND CMAKE_TOOLCHAIN_FILE)
    include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
endif()

project(ghvita C)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-format-truncation -O2")

# the menus' and the downloader's code for size: the executable's code has to end short of a 1 MB boundary, or
# vita-elf-create has no room for its tables ("segment 1 overlaps"), and none of this runs in a song
set_source_files_properties(src/main.c src/shrink.c src/rbcon.c src/moggdec.c src/songconv.c src/dl.c src/net.c src/json.c src/songs.c src/career.c src/replay.c PROPERTIES COMPILE_OPTIONS -Os)
# the echo canceller is all float loops: let them use NEON
set_source_files_properties(src/aec.c PROPERTIES COMPILE_OPTIONS "-O2;-ffast-math")
# its memory is one block read as whatever's in it
set_source_files_properties(src/ppmd7.c PROPERTIES COMPILE_FLAGS -fno-strict-aliasing)
set_source_files_properties(src/band3d.c src/crowd3d.c PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math")   # the band's CPU skinning
set(SRCS src/main.c src/player.c src/achieve.c src/game.c src/gfx.c src/font.c src/audio.c src/decoder.c src/resamp.c src/cues.c src/chart.c src/backing.c src/arcade.c src/songs.c src/career.c src/songconv.c
         src/res.c src/json.c src/net.c src/dl.c src/mega.c src/aes128.c src/moggdec.c src/rar.c src/ppmd7.c src/tour.c src/vocals.c src/rbcon.c src/shrink.c src/band3d.c src/replay.c src/voicefx.c src/aec.c
         src/update.c src/update_apply.c src/p2p.c src/phone.c src/mp.c src/relay.c src/disc.c src/xma.c src/ownshots.c src/alive.c src/stagefx.c src/ambient.c src/crisp.c src/made.c src/lang.c src/cards.c src/faces.c src/wtcam.c src/lightshow.c src/wtcrowd.c src/crowd3d.c src/bakefs.c)

# the build's number is how many commits it has: a release is tagged with the same one (tools/release.py)
execute_process(COMMAND git rev-list --count HEAD WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} OUTPUT_VARIABLE GHV_COMMITS OUTPUT_STRIP_TRAILING_WHITESPACE)
if (NOT GHV_BUILD)
    set(GHV_BUILD ${GHV_COMMITS})
endif()
set_source_files_properties(src/update.c src/main.c src/replay.c src/band3d.c src/game.c src/bakefs.c src/p2p.c src/songs.c src/made.c src/gfx.c PROPERTIES COMPILE_DEFINITIONS GHV_BUILD=${GHV_BUILD})

if (VITA)
    set(VITA_APP_NAME "Guitar Hero: Stage Dive")
    set(VITA_TITLEID "GHVX00001")   # GHSD's Vita ID stays GHVX00001 so installed copies auto-update; another build uses GHVT00001 and would overwrite them
    set(VITA_VERSION "01.00")
    add_definitions(-D__vita__)
    add_executable(ghvita ${SRCS} src/plat_vita.c)
    # its small maths where they're used, not calls (src/vita_math.h); a square root is one instruction when nobody asks for errno. The game's only: put before
    # the updater's files too it met a logf there that wasn't the library's, and v1284 never came out
    target_compile_options(ghvita PRIVATE -fno-math-errno -include ${CMAKE_SOURCE_DIR}/src/vita_math.h)
    # vita-elf-create needs ~5.5 KB between the end of the first LOAD segment (0x8137fc00) and the next one. The
    # linker puts .init_array/.fini_array at 0x81380000 by default, right in that gap, so move them (and .data,
    # which follows) past it. 0x81480000: the code reached 0x813bf140 on 2026-12-04 and 0x813c0000 left 3.7 KB, under the
    # 5.5 KB the tool needs (every Vita release failed). 0x81800000: past 0x81480000 on 2026-12-24 (the link failed). Only an
    # address: the Vita loads the two parts apart, and what's between them takes no memory. 3.5 MB to grow into.
    # --wrap=fopen: the World Tour bake read in place (src/bakefs.c); --wrap=__sfp: the lock newlib hasn't (src/plat_vita.c)
    set_target_properties(ghvita PROPERTIES LINK_FLAGS "-Wl,--section-start=.init_array=0x81800000 -Wl,--wrap=fopen -Wl,--wrap=__sfp")
    target_include_directories(ghvita PRIVATE $ENV{VITASDK}/arm-vita-eabi/include/opus)
    if (GHV_VITATEST)       # the emulated Vita's own tests (test/vita_test.inc): a script of buttons, pictures of the screen
        set_property(SOURCE src/plat_vita.c src/band3d.c src/game.c APPEND PROPERTY COMPILE_DEFINITIONS GHV_VITATEST)
        set_target_properties(ghvita PROPERTIES LINK_FLAGS "-Wl,--section-start=.init_array=0x81800000 -Wl,--wrap=fopen -Wl,--wrap=__sfp -Wl,--wrap=sceClibMspaceCreate -Wl,--wrap=sceClibMspaceMalloc -Wl,--wrap=sceClibMspaceCalloc -Wl,--wrap=sceClibMspaceMemalign -Wl,--wrap=sceClibMspaceRealloc -Wl,--wrap=sceClibMspaceFree -Wl,--wrap=sceClibMspaceMallocStats -Wl,--wrap=sceClibMemcpy -Wl,--wrap=sceDmacMemcpy -Wl,--wrap=sceClibMemset -Wl,--wrap=glCompressedTexImage2D -Wl,--wrap=sceGxmTransferCopy -Wl,--wrap=sceIoOpen -Wl,--wrap=sceIoClose -Wl,--wrap=sceIoRead -Wl,--wrap=sceIoPread -Wl,--wrap=sceIoWrite -Wl,--wrap=sceIoGetstat -Wl,--wrap=sceIoDopen -Wl,--wrap=sceIoDread -Wl,--wrap=sceIoDclose -Wl,--wrap=sceIoRemove -Wl,--wrap=sceIoRename -Wl,--wrap=sceIoMkdir")
    endif()
    # curl on mbedTLS (vdpm's curl-mbedtls): the plain curl package is built on OpenSSL, and the builds made with it
    # (62 to 72) look not to reach GitHub from a Vita, where the mbedTLS ones always have
    target_link_libraries(ghvita
        curl mbedtls mbedx509 mbedcrypto archive un7zip bz2 zstd z
        opusfile opus mpg123 vorbisfile vorbis ogg
        SceNet_stub SceNetCtl_stub SceSysmem_stub SceKernelModulemgr_stub SceProcessmgr_stub
        vitaGL vitashark SceShaccCgExt mathneon taihen_stub SceShaccCg_stub
        SceKernelDmacMgr_stub SceDisplay_stub SceCtrl_stub SceTouch_stub SceMotion_stub
        SceAudio_stub SceSysmodule_stub SceGxm_stub SceCommonDialog_stub SceAppMgr_stub SceAppUtil_stub
        ScePower_stub SceIofilemgr_stub SceKernelThreadMgr_stub SceLibKernel_stub SceHid_stub SceRtc_stub
        SceIme_stub SceAudioIn_stub
        pthread stdc++ m c)
    vita_create_self(eboot.bin ghvita UNSAFE)
    # A tiny separate title: with the game closed it moves a staged update into the game's app directory. A running
    # game may not write there (the Vita mounts its own ux0:app read-only), but another title can. Install it once
    # alongside the game; every later update hands over to it.
    add_executable(updater src/updater_main.c src/update_apply.c)
    target_link_libraries(updater SceAppMgr_stub SceLibKernel_stub SceKernelThreadMgr_stub SceIofilemgr_stub SceProcessmgr_stub SceSysmem_stub pthread c)
    vita_create_self(updater.bin updater UNSAFE)
    # vita_create_vpk can't be used twice (it appends to a shared cache string), so pack the updater by hand
    set(UPDATER_SFO ${CMAKE_CURRENT_BINARY_DIR}/updater_param.sfo)
    add_custom_command(OUTPUT ${UPDATER_SFO}
        COMMAND ${VITA_MKSFOEX} -s APP_VER=${VITA_VERSION} -s TITLE_ID=GHVUPD001 "Stage Dive Updater" ${UPDATER_SFO}
        DEPENDS updater.bin
        COMMENT "Generating param.sfo for the updater"
        VERBATIM)
    set(UPDATER_VPK_OUT ${CMAKE_CURRENT_BINARY_DIR}/GHVitaUpdater.vpk.out)
    add_custom_command(OUTPUT ${UPDATER_VPK_OUT}
        COMMAND ${VITA_PACK_VPK} -s ${UPDATER_SFO} -b ${CMAKE_CURRENT_BINARY_DIR}/updater.bin
            -a ${CMAKE_SOURCE_DIR}/vita/sce_sys/icon0.png=sce_sys/icon0.png
            -a ${CMAKE_SOURCE_DIR}/vita/sce_sys/livearea/contents/bg.png=sce_sys/livearea/contents/bg.png
            -a ${CMAKE_SOURCE_DIR}/vita/sce_sys/livearea/contents/startup.png=sce_sys/livearea/contents/startup.png
            -a ${CMAKE_SOURCE_DIR}/vita/sce_sys/livearea/contents/template.xml=sce_sys/livearea/contents/template.xml
            ${UPDATER_VPK_OUT}
        DEPENDS ${UPDATER_SFO} updater.bin
        COMMENT "Building the updater VPK"
        VERBATIM)
    add_custom_target(GHVitaUpdater.vpk ALL DEPENDS ${UPDATER_VPK_OUT}
        COMMAND ${CMAKE_COMMAND} -E copy "${UPDATER_VPK_OUT}" GHVitaUpdater.vpk)
    # everything in assets/ goes in the package under assets/
    file(GLOB_RECURSE ASSET_FILES RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/assets/*)
    # (the venues' soft shadows: the Vita draws them without, a fifth fewer vertices)
    list(FILTER ASSET_FILES EXCLUDE REGEX "^assets/venue_shade/")
    set(VPK_FILES)
    foreach(f ${ASSET_FILES})
        list(APPEND VPK_FILES FILE ${CMAKE_SOURCE_DIR}/${f} ${f})
    endforeach()
    file(GLOB_RECURSE SYS_FILES RELATIVE ${CMAKE_SOURCE_DIR}/vita CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/vita/sce_sys/*)
    foreach(f ${SYS_FILES})
        list(APPEND VPK_FILES FILE ${CMAKE_SOURCE_DIR}/vita/${f} ${f})
    endforeach()
    # the extended memory (109 MB more for a game): in the package's param.sfo, so it takes installing the VPK once - an
    # update from inside the game only brings the program and the assets, and runs with the memory it had
    set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE2=12")
    vita_create_vpk(GHVita.vpk ${VITA_TITLEID} eboot.bin
        VERSION ${VITA_VERSION}
        NAME ${VITA_APP_NAME}
        ${VPK_FILES})
elseif(WIN32)
    # Windows (MSYS2's MinGW-w64, .github/workflows/windows.yml): the libraries from its packages, found by pkg-config
    find_package(SDL2 REQUIRED)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(DEPS REQUIRED libcurl libarchive opusfile opus vorbisfile vorbis ogg libmpg123 zlib)
    # the .exe's icon (tools/mkicons.py)
    set(GHV_RC)
    if(EXISTS ${CMAKE_SOURCE_DIR}/vita/icons/ghvita.ico)
        enable_language(RC)
        file(WRITE ${CMAKE_BINARY_DIR}/ghvita.rc "1 ICON \"${CMAKE_SOURCE_DIR}/vita/icons/ghvita.ico\"\n")
        set(GHV_RC ${CMAKE_BINARY_DIR}/ghvita.rc)
    endif()
    add_executable(ghvita WIN32 ${SRCS} src/plat_sdl.c ${GHV_RC})
    target_compile_options(ghvita PRIVATE -include ${CMAKE_SOURCE_DIR}/src/wincompat.h)
    target_include_directories(ghvita PRIVATE ${DEPS_INCLUDE_DIRS} src/ext/include)
    target_compile_definitions(ghvita PRIVATE SDL_MAIN_HANDLED)
    if(GHV_WIN_STATIC)
        # 32-bit Windows, cross-built on Linux with vcpkg's static libraries (windows.yml's exe32): one exe, no DLLs -
        # each library's own dependencies from its .pc, and what Windows itself gives them
        if(TARGET SDL2::SDL2-static)
            set(GHV_SDL SDL2::SDL2-static)
        else()
            set(GHV_SDL SDL2::SDL2)
        endif()
        target_link_directories(ghvita PRIVATE ${DEPS_STATIC_LIBRARY_DIRS})
        target_link_libraries(ghvita ${GHV_SDL} opengl32 ${DEPS_STATIC_LIBRARIES} winmm ws2_32 crypt32 bcrypt iphlpapi
                              secur32 setupapi imm32 version ole32 oleaut32 uuid shlwapi advapi32 user32 gdi32 m pthread -static)
    else()
        target_link_libraries(ghvita SDL2::SDL2 opengl32 ${DEPS_LIBRARIES} winmm ws2_32 m)
    endif()
else()
    find_package(SDL2 REQUIRED)
    add_executable(ghvita ${SRCS} src/plat_sdl.c)
    # the system has the libraries but not all their headers: the VitaSDK's Vorbis ones (in src/ext/include) are the
    # same API, and the rest come from the -dev packages unpacked under PCDEPS (apt-get download + dpkg-deb -x)
    set(PCDEPS "$ENV{HOME}/opt/pcdeps/root/usr/include" CACHE PATH "unpacked -dev package headers")
    target_include_directories(ghvita PRIVATE ${SDL2_INCLUDE_DIRS} src/ext/include ${PCDEPS} ${PCDEPS}/opus
                               ${PCDEPS}/x86_64-linux-gnu)
    set(L /usr/lib/x86_64-linux-gnu)
    # -DGHV_GLES=ON: the desktop build on OpenGL ES 1.1, as the Android build draws (to test that path here)
    option(GHV_GLES "draw with OpenGL ES 1.1" OFF)
    # -DGHV_BAKEFS_TEST=ON: the Vita's way with the World Tour bake (read in place, src/bakefs.c), here, with GHV_BAKEFS=1
    option(GHV_BAKEFS_TEST "read the disc bake in place (as the Vita does)" OFF)
    if(GHV_BAKEFS_TEST)
        target_compile_definitions(ghvita PRIVATE GHV_BAKEFS_TEST=1)
        target_link_options(ghvita PRIVATE -Wl,--wrap=fopen -Wl,--wrap=fopen64)
    endif()
    # -DGHV_CORE=ON: on OpenGL 3.3's core profile, as the PS5 build draws (src/gl_core.c)
    option(GHV_CORE "draw with OpenGL's core profile" OFF)
    if(GHV_CORE)
        target_sources(ghvita PRIVATE src/gl_core.c)
        target_compile_definitions(ghvita PRIVATE GHV_CORE=1)
    endif()
    # -DGHV_CORE=ON -DGHV_ES3=ON: the same on OpenGL ES 3, as a phone that's strong enough draws
    option(GHV_ES3 "draw with OpenGL ES 3 (with GHV_CORE)" OFF)
    if(GHV_ES3)
        target_compile_definitions(ghvita PRIVATE GHV_ES3=1)
        set(GHV_GL_LIB GLESv2)
    elseif(GHV_GLES)
        target_compile_definitions(ghvita PRIVATE GHV_GLES=1)
        set(GHV_GL_LIB GLESv1_CM)
    else()
        set(GHV_GL_LIB GL)
    endif()
    # with the -dev packages installed (the Linux workflow), pkg-config finds them; else the libraries by their names
    find_package(PkgConfig)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(DEPS libcurl libarchive opusfile opus vorbisfile vorbis ogg libmpg123)
    endif()
    if(DEPS_FOUND)
        target_include_directories(ghvita PRIVATE ${DEPS_INCLUDE_DIRS})
        target_link_libraries(ghvita ${SDL2_LIBRARIES} ${GHV_GL_LIB} z ${DEPS_LIBRARIES} pthread m)
    else()
        target_link_libraries(ghvita ${SDL2_LIBRARIES} ${GHV_GL_LIB} z
            ${L}/libcurl.so.4 ${L}/libarchive.so.13
            ${L}/libopusfile.so.0 ${L}/libopus.so.0 ${L}/libmpg123.so.0
            ${L}/libvorbisfile.so.3 ${L}/libvorbis.so.0 ${L}/libogg.so.0 pthread m)
    endif()
endif()
