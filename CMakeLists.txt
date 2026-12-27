cmake_minimum_required(VERSION 3.21)
project(utmtftm VERSION 0.6.10 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/dist)
# The program knows its own version, so it can tell when GitHub has a newer one (src/update.h).
add_compile_definitions(UTMTFTM_VERSION="${PROJECT_VERSION}")
# Stick drift is in the Windows version only, for now. The Steam Frame's sticks are TMR (magnets) and don't wear the way
# a Quest's do, so the Frame's driver and program leave sticks alone (16 November).
if(WIN32)
  set(UTMTFTM_STICK_DRIFT 1)
else()
  set(UTMTFTM_STICK_DRIFT 0)
endif()
add_compile_definitions(UTMTFTM_STICK_DRIFT=${UTMTFTM_STICK_DRIFT})

# The version written into the Windows files' Details tab, the installer's included. GitHub's build sets it to the version
# it packs ("0.6.4", or "0.0.0-1a2b3c4" for a build that isn't a release) so every file in a release says the same thing,
# which code signing checks. Anywhere else it's this project's version.
if(DEFINED ENV{UTMTFTM_PRODUCT_VERSION} AND NOT "$ENV{UTMTFTM_PRODUCT_VERSION}" STREQUAL "")
  set(UTMTFTM_PRODUCT_VERSION "$ENV{UTMTFTM_PRODUCT_VERSION}")
else()
  set(UTMTFTM_PRODUCT_VERSION "${PROJECT_VERSION}")
endif()
string(REGEX MATCH "^([0-9]+)\\.([0-9]+)\\.([0-9]+)" _v "${UTMTFTM_PRODUCT_VERSION}")
if(NOT _v)
  message(FATAL_ERROR "UTMTFTM_PRODUCT_VERSION '${UTMTFTM_PRODUCT_VERSION}' doesn't start with a version like 0.6.4")
endif()
set(RC_NUMBERS "${CMAKE_MATCH_1},${CMAKE_MATCH_2},${CMAKE_MATCH_3},0")
# Makes the Details-tab resource for one Windows file and adds it to that target.
function(utmtftm_version_info target file description type)
  if(NOT WIN32)
    return()
  endif()
  set(RC_FILE "${file}")
  set(RC_NAME "${target}")
  set(RC_DESCRIPTION "${description}")
  set(RC_TYPE "${type}")
  configure_file(${CMAKE_SOURCE_DIR}/packaging/version.rc.in ${CMAKE_BINARY_DIR}/${target}_version.rc @ONLY)
  target_sources(${target} PRIVATE ${CMAKE_BINARY_DIR}/${target}_version.rc)
endfunction()

if(WIN32)
  set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)

  # Installed by vcpkg from vcpkg.json (triplet x64-windows-static).
  set(DEPS ${CMAKE_SOURCE_DIR}/vcpkg_installed/x64-windows-static)

  add_compile_definitions(_USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS CAIRO_WIN32_STATIC_BUILD)
  add_compile_options(/utf-8 /W3)
  include_directories(src third_party/openvr/headers ${DEPS}/include ${DEPS}/include/cairo)
  link_directories(third_party/openvr/lib ${DEPS}/lib)

  set(PLATFORM_SRC src/platform_windows.cpp)
  set(UPLOAD_SRC src/d3dupload.cpp)
  set(UPLOAD_LIBS d3d11 dxgi)
  # zlib's file name changes between versions: zs.lib up to 1.3, libzs.lib from vcpkg's zlib 1.4 (20 November 2026,
  # when a fresh install on GitHub stopped linking). Whichever is there.
  find_library(ZLIB_STATIC NAMES zs libzs zlib zlibstatic z PATHS ${DEPS}/lib NO_DEFAULT_PATH REQUIRED)
  set(CAIRO_LIBS cairo pixman-1 libpng16 ${ZLIB_STATIC} pthreadVC3 gdi32 msimg32 dwrite d2d1 windowscodecs user32 ole32)
  set(JSON_LIBS jsoncpp shell32 advapi32 winhttp ole32)
  set(THREAD_LIBS "")
  set(DRIVER_DIR ${CMAKE_SOURCE_DIR}/dist/driver/bin/win64)
else()
  if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    message(FATAL_ERROR "The Linux build is for the Steam Frame, which is ARM64: third_party/openvr only has the library for that.")
  endif()

  find_package(PkgConfig REQUIRED)
  find_package(Threads REQUIRED)
  pkg_check_modules(CAIRO REQUIRED cairo)
  pkg_check_modules(FREETYPE REQUIRED freetype2)
  pkg_check_modules(VULKAN REQUIRED vulkan)

  # cairo, FreeType, Vulkan and the C library come from SteamOS. Everything else is inside the program, so it doesn't
  # matter which compiler version built it or what's installed on the headset. -fsigned-char: plain char is unsigned on
  # ARM and signed on x86, and this keeps it the way the Windows build has been tested.
  add_compile_options(-Wall -Wno-unused-parameter -fsigned-char -fvisibility=hidden)
  add_link_options(-static-libstdc++ -static-libgcc -Wl,--as-needed -Wl,--disable-new-dtags)
  include_directories(src third_party/openvr/headers ${CAIRO_INCLUDE_DIRS} ${FREETYPE_INCLUDE_DIRS} ${VULKAN_INCLUDE_DIRS})
  link_directories(third_party/openvr/bin/linuxarm64)

  # The same version the Windows build gets from vcpkg, built in because distributions disagree on how they package it.
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)
  include(FetchContent)
  set(BUILD_SHARED_LIBS OFF)
  set(BUILD_STATIC_LIBS ON)
  set(BUILD_OBJECT_LIBS OFF)
  set(JSONCPP_WITH_TESTS OFF)
  set(JSONCPP_WITH_POST_BUILD_UNITTEST OFF)
  set(JSONCPP_WITH_PKGCONFIG_SUPPORT OFF)
  set(JSONCPP_WITH_CMAKE_PACKAGE OFF)
  FetchContent_Declare(jsoncpp
    URL https://github.com/open-source-parsers/jsoncpp/archive/refs/tags/1.9.6.tar.gz
    URL_HASH SHA256=f93b6dd7ce796b13d02c108bc9f79812245a82e577581c4c9aabe57075c90ea2)
  FetchContent_MakeAvailable(jsoncpp)

  # At run time OpenVR's loader is the one SteamVR keeps on the Frame. Valve's prebuilt ARM64 copy in the SDK is only for
  # linking and the tests here: it looks for its settings in /data/work, an Android path, so it can't find SteamVR on a Frame.
  set(CMAKE_BUILD_WITH_INSTALL_RPATH ON)
  set(CMAKE_INSTALL_RPATH "/opt/steamvr/bin/linuxarm64:\$ORIGIN")

  set(PLATFORM_SRC src/platform_linux.cpp)
  set(UPLOAD_SRC src/vkupload.cpp)
  set(UPLOAD_LIBS ${VULKAN_LIBRARIES})
  set(CAIRO_LIBS ${CAIRO_LIBRARIES} ${FREETYPE_LIBRARIES})
  set(JSON_LIBS jsoncpp_static)
  set(THREAD_LIBS Threads::Threads ${CMAKE_DL_LIBS})
  set(DRIVER_DIR ${CMAKE_SOURCE_DIR}/dist/driver/bin/linuxarm64)
endif()

set(COMMON_LIBS openvr_api ${JSON_LIBS})

# The SteamVR driver add-on: moves the hand controllers for every game, from inside SteamVR.
add_library(driver_utmtftm SHARED src/driver/driver_main.cpp)
set_target_properties(driver_utmtftm PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${DRIVER_DIR} LIBRARY_OUTPUT_DIRECTORY ${DRIVER_DIR} PREFIX "")
utmtftm_version_info(driver_utmtftm driver_utmtftm.dll "UTMTFTM SteamVR driver add-on" VFT_DLL)
if(NOT WIN32)
  # It lives inside SteamVR, so nothing of ours may be visible to the libraries already in there.
  target_link_options(driver_utmtftm PRIVATE -Wl,-z,defs -Wl,--exclude-libs,ALL)
endif()

add_executable(utmtftm src/main.cpp src/store.cpp src/sticks.cpp src/bindings.cpp src/update.cpp ${PLATFORM_SRC} src/ui.cpp src/glove.cpp ${UPLOAD_SRC})
target_link_libraries(utmtftm PRIVATE ${COMMON_LIBS} ${CAIRO_LIBS} ${UPLOAD_LIBS} ${THREAD_LIBS})
utmtftm_version_info(utmtftm utmtftm.exe "UTMTFTM" VFT_APP)
add_custom_command(TARGET utmtftm POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/input ${CMAKE_SOURCE_DIR}/dist/input
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/driver ${CMAKE_SOURCE_DIR}/dist/driver
  VERBATIM)
if(WIN32)
  # WIN32 + mainCRTStartup: no console window when SteamVR starts it, and main() stays main().
  set_target_properties(utmtftm PROPERTIES WIN32_EXECUTABLE TRUE)
  target_link_options(utmtftm PRIVATE /ENTRY:mainCRTStartup)
  add_custom_command(TARGET utmtftm POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/third_party/openvr/bin/openvr_api.dll ${CMAKE_SOURCE_DIR}/dist/
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/utmtftm.vrmanifest ${CMAKE_SOURCE_DIR}/install.cmd ${CMAKE_SOURCE_DIR}/uninstall.cmd ${CMAKE_SOURCE_DIR}/dist/
    VERBATIM)
else()
  # The dashboard's text. Windows has its own font for this.
  add_custom_command(TARGET utmtftm POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/third_party/openvr/bin/linuxarm64/libopenvr_api.so ${CMAKE_SOURCE_DIR}/dist/
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/third_party/fonts/Barlow ${CMAKE_SOURCE_DIR}/dist/fonts
    VERBATIM)
endif()
add_custom_command(TARGET utmtftm POST_BUILD
  COMMAND $<TARGET_FILE:utmtftm> --write-icon ${CMAKE_SOURCE_DIR}/dist/utmtftm.png
  VERBATIM)
add_dependencies(utmtftm driver_utmtftm)

# Offline tests: no headset, no SteamVR.
add_executable(test_ghost tests/test_ghost.cpp)

add_executable(test_macro tests/test_macro.cpp)

# Lying-down mode: the turned play space, and every way SteamVR or the headset can change it underneath, on a pretend SteamVR.
add_executable(test_liedown tests/test_liedown.cpp)

# The updater: versions, what GitHub says, the checksum, and a whole check and install against a pretend GitHub.
add_executable(test_update tests/test_update.cpp src/update.cpp ${PLATFORM_SRC})
target_link_libraries(test_update PRIVATE ${JSON_LIBS} ${THREAD_LIBS})

# The click sounds: the sound data, which tap gets which, and what a tap costs (timed with the volume at zero).
add_executable(test_uisound tests/test_uisound.cpp ${PLATFORM_SRC})
target_link_libraries(test_uisound PRIVATE ${COMMON_LIBS})

# Decaffeinate's filter on made-up hands: how much shake it takes out and how late it makes a moving hand.
add_executable(test_decaf tests/test_decaf.cpp)
target_link_libraries(test_decaf PRIVATE ${CAIRO_LIBS})
# Stick drift: the maths on made-up worn sticks, and the page's whole check run the way the app runs it.
if(UTMTFTM_STICK_DRIFT)
  add_executable(test_drift tests/test_drift.cpp src/sticks.cpp src/ui.cpp src/glove.cpp ${PLATFORM_SRC})
  target_link_libraries(test_drift PRIVATE ${JSON_LIBS} ${CAIRO_LIBS})
  add_dependencies(test_drift utmtftm)
endif()

# The hands on the page: measured from every kind of SteamVR file, and none drawn without them. And the README's pictures.
add_executable(test_hands tests/test_hands.cpp src/ui.cpp src/update.cpp ${PLATFORM_SRC} src/glove.cpp)
target_link_libraries(test_hands PRIVATE ${JSON_LIBS} ${CAIRO_LIBS} ${THREAD_LIBS})
add_dependencies(test_hands utmtftm)

add_executable(test_ui tests/test_ui.cpp src/ui.cpp src/update.cpp ${PLATFORM_SRC} src/glove.cpp)
target_link_libraries(test_ui PRIVATE ${JSON_LIBS} ${CAIRO_LIBS} ${THREAD_LIBS})
add_dependencies(test_ui utmtftm)

add_executable(test_session tests/test_session.cpp src/store.cpp ${PLATFORM_SRC})
target_link_libraries(test_session PRIVATE ${COMMON_LIBS})
add_dependencies(test_session utmtftm input_files)  # reads dist/input/hand_weights.json, as the Frame test kit has it

add_executable(test_driver tests/test_driver.cpp)
target_link_libraries(test_driver PRIVATE ${THREAD_LIBS})
add_dependencies(test_driver driver_utmtftm)

add_executable(test_bindings tests/test_bindings.cpp src/bindings.cpp src/ui.cpp src/update.cpp src/glove.cpp ${PLATFORM_SRC})
target_link_libraries(test_bindings PRIVATE ${JSON_LIBS} ${CAIRO_LIBS} ${THREAD_LIBS})
target_include_directories(test_bindings PRIVATE tests)
# The label table is data, so a change to it has to reach dist without anything being relinked.
add_custom_target(input_files ALL COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/input ${CMAKE_SOURCE_DIR}/dist/input VERBATIM)
add_dependencies(test_bindings input_files)
add_dependencies(test_bindings utmtftm)

add_executable(test_controllers tests/test_controllers.cpp ${PLATFORM_SRC})
target_link_libraries(test_controllers PRIVATE ${JSON_LIBS})
add_dependencies(test_controllers utmtftm)

# Review tool for the bindings page against the real SteamVR. It only reads. Needs SteamVR running.
add_executable(bind_sheet tests/bind_sheet.cpp src/bindings.cpp src/ui.cpp src/glove.cpp ${PLATFORM_SRC})
target_link_libraries(bind_sheet PRIVATE ${COMMON_LIBS} ${CAIRO_LIBS})
add_dependencies(bind_sheet utmtftm)

if(WIN32)
  # Tries the button hook against the real SteamVR, with its null headset and a pretend controller. See tests/real_steamvr/run.ps1.
  add_library(driver_testctl SHARED tests/real_steamvr/driver_testctl.cpp)
  set_target_properties(driver_testctl PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/dist/real_steamvr)
  # Lying-down mode: does the real SteamVR keep a turned play space, and do games see what liedown.h says? run.ps1 -Check real_lie_check.
  add_executable(real_lie_check tests/real_steamvr/real_lie_check.cpp)
  target_link_libraries(real_lie_check PRIVATE openvr_api)
  set_target_properties(real_lie_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/dist/real_steamvr)
  # Who gets the trigger while placing: the game before the first grab, UTMTFTM alone after. run.ps1 -Check real_input_check.
  add_executable(real_input_check tests/real_steamvr/real_input_check.cpp)
  target_link_libraries(real_input_check PRIVATE openvr_api d3d11 dxgi)
  set_target_properties(real_input_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/dist/real_steamvr)
  add_dependencies(real_input_check input_files)  # reads dist/input/actions.json, the manifest the add-on ships
  # Close and Restart: SteamVR starts the real program from dist, which is asked to restart twice and close. run.ps1 -Check real_close_check.
  add_executable(real_close_check tests/real_steamvr/real_close_check.cpp)
  target_link_libraries(real_close_check PRIVATE openvr_api)
  set_target_properties(real_close_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/dist/real_steamvr)
  add_dependencies(real_close_check utmtftm)
  add_executable(real_hook_check tests/real_steamvr/real_hook_check.cpp)
  target_link_libraries(real_hook_check PRIVATE openvr_api d3d11 dxgi)
  set_target_properties(real_hook_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/dist/real_steamvr)
  # The overlay picture hand-over against the real SteamVR, with the card idle and with a pretend heavy game. run.ps1 -Check real_upload_check.
  add_executable(real_upload_check tests/real_steamvr/real_upload_check.cpp src/d3dupload.cpp src/ui.cpp src/glove.cpp ${PLATFORM_SRC})
  target_link_libraries(real_upload_check PRIVATE openvr_api d3d11 dxgi d3dcompiler ${JSON_LIBS} ${CAIRO_LIBS})
  set_target_properties(real_upload_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/dist/real_steamvr)
  add_custom_command(TARGET real_hook_check POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/third_party/openvr/bin/openvr_api.dll ${CMAKE_SOURCE_DIR}/dist/real_steamvr/
    VERBATIM)

  # Review tool for the hand on every controller SteamVR can draw. Needs SteamVR installed.
  add_executable(glove_sheet tests/glove_sheet.cpp src/ui.cpp src/glove.cpp ${PLATFORM_SRC})
  target_link_libraries(glove_sheet PRIVATE ${COMMON_LIBS} ${CAIRO_LIBS})
  add_dependencies(glove_sheet utmtftm)
else()
  # A stand-in for SteamVR, so the real program can run on a machine with no headset. See tests/test_frame_run.sh.
  add_library(fake_vrclient SHARED tests/fake_steamvr.cpp tests/fake_vrserver.cpp src/bindings.cpp src/ui.cpp src/glove.cpp ${PLATFORM_SRC})
  target_include_directories(fake_vrclient PRIVATE tests)
  set_target_properties(fake_vrclient PROPERTIES PREFIX "" OUTPUT_NAME vrclient LIBRARY_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/dist/fake_steamvr)
  target_link_libraries(fake_vrclient PRIVATE ${JSON_LIBS} ${CAIRO_LIBS} ${UPLOAD_LIBS} ${THREAD_LIBS})
  target_link_options(fake_vrclient PRIVATE -Wl,--exclude-libs,ALL)
  add_dependencies(fake_vrclient utmtftm)
endif()
