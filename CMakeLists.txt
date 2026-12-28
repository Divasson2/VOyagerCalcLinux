# SPDX-License-Identifier: MIT
# Copyright (c) 2026 José González Divassón
#
# VoyagerCalc for Linux: Qt 6 front end around the C emulator core in core/.
# Build:  cmake -S . -B build -G Ninja [-DCMAKE_PREFIX_PATH=/path/to/Qt/6.x/gcc_64] && cmake --build build
cmake_minimum_required(VERSION 3.21)
project(VoyagerCalc VERSION 1.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Test)
# llvm-mingw Qt kits from aqt can ship with zstd disabled. Host rcc 6.8 would otherwise emit
# zstd-compressed resources that the Windows Qt libraries cannot register (undefined qResourceFeatureZstd).
if(WIN32 AND DEFINED QT_FEATURE_zstd AND NOT QT_FEATURE_zstd)
  set_source_files_properties(resources/voyagercalc.qrc PROPERTIES AUTORCC_OPTIONS "--no-zstd")
endif()

# --- the emulator core (plain C11) --------------------------------------
set(CORE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/core")
file(GLOB CORE_SOURCES CONFIGURE_DEPENDS "${CORE_DIR}/src/*.c")
add_library(voyagercore STATIC ${CORE_SOURCES})
target_include_directories(voyagercore PUBLIC "${CORE_DIR}/include")
if(NOT MSVC)
  target_link_libraries(voyagercore PUBLIC m)
  target_compile_options(voyagercore PRIVATE -O2)
endif()

# --- the logic: engine, machine, inspector, analysis, documents, PDF, USB link (QtCore + QtGui, no widgets) --------
set(LOGIC_SOURCES
  src/Emulator.cpp src/Machine.cpp src/Inspector.cpp src/Model.cpp src/ProgramAnalysis.cpp src/ProgramDocument.cpp
  src/Stores.cpp src/Modules.cpp src/EngineWorker.cpp src/KeyGlyphs.cpp src/PdfExport.cpp src/KeyClick.cpp src/Matrix15.cpp src/Manz15C.cpp src/ProgramEntry15.cpp src/ProgramText.cpp src/ProgramEntry.cpp src/CalcActions.cpp
  src/usb/CalculatorLink.cpp src/usb/UsbLog.cpp src/usb/StepGuard.cpp src/usb/UsbPlatform.cpp
  src/usb/PortTransport.cpp src/usb/UsbSelfTestPort.cpp src/usb/SambaSerial.cpp)
# the USB transport of each operating system: Linux = /dev/hidrawN + udev rule; Windows = SetupAPI + hid.dll (no driver, no setup)
if(WIN32)
  list(APPEND LOGIC_SOURCES src/usb/WinHidBackend.cpp)
else()
  list(APPEND LOGIC_SOURCES src/usb/UsbPermissions.cpp src/usb/HidrawTransport.cpp src/usb/UsbSelfTest.cpp)
endif()
add_library(voyagerlogic STATIC ${LOGIC_SOURCES} resources/voyagercalc.qrc)
target_include_directories(voyagerlogic PUBLIC src)
target_link_libraries(voyagerlogic PUBLIC voyagercore Qt6::Core Qt6::Gui)
if(WIN32)
  target_link_libraries(voyagerlogic PUBLIC hid setupapi winmm)   # winmm: PlaySound for the key click
else()
  find_package(Threads REQUIRED)
  target_link_libraries(voyagerlogic PUBLIC Threads::Threads ${CMAKE_DL_LIBS})   # KeyClick: playback thread, dlopen of the audio libraries
endif()

# --- the widgets -----------------------------------------------------------------------------------------------
set(UI_SOURCES "")
foreach(f LcdPainter CalculatorWidget InspectorPanel BackWindow ProgramInfoDialog WelcomeWidget MatrixEditor PasteProgramDialog FirmwareWizardDialog MainWindow)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/${f}.cpp")
    list(APPEND UI_SOURCES src/${f}.cpp)
  endif()
endforeach()
add_library(voyagerui STATIC ${UI_SOURCES})
# A development build can say e.g. "0.7.9-dev" (About, --version) with -DVC_VERSION_SUFFIX=-dev; releases leave it empty.
set(VC_VERSION_SUFFIX "" CACHE STRING "Text after the version number (\"-dev\" for development builds, empty for a release)")
target_compile_definitions(voyagerlogic PUBLIC VOYAGERCALC_VERSION="${PROJECT_VERSION}${VC_VERSION_SUFFIX}")
target_link_libraries(voyagerui PUBLIC voyagerlogic Qt6::Widgets)

if(WIN32)
  # Windows: the program is a GUI-subsystem exe with an icon and version resource; voyagercalc-cli.exe is the same program as a console exe
  # (--usb-selftest, --version print into the terminal).
  # VERSIONINFO is generated from PROJECT_VERSION so the Properties pane cannot drift from the CMake version.
  if(PROJECT_VERSION_TWEAK STREQUAL "")
    set(_vc_ver_tweak 0)
  else()
    set(_vc_ver_tweak "${PROJECT_VERSION_TWEAK}")
  endif()
  set(VC_FILEVERSION_CSV "${PROJECT_VERSION_MAJOR},${PROJECT_VERSION_MINOR},${PROJECT_VERSION_PATCH},${_vc_ver_tweak}")
  file(TO_CMAKE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/voyagercalc.ico" VC_WIN_ICON)
  configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/voyagercalc.rc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/voyagercalc.rc"
    @ONLY)
  set(_vc_win_rc "${CMAKE_CURRENT_BINARY_DIR}/voyagercalc.rc")
  set_source_files_properties(${_vc_win_rc} PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/voyagercalc.ico")
  add_executable(voyagercalc WIN32 src/main.cpp ${_vc_win_rc})
  add_executable(voyagercalc-cli src/main.cpp ${_vc_win_rc})
  target_link_libraries(voyagercalc-cli PRIVATE voyagerui)
  set_target_properties(voyagercalc-cli PROPERTIES WIN32_EXECUTABLE OFF)
else()
  add_executable(voyagercalc src/main.cpp)
endif()
target_link_libraries(voyagercalc PRIVATE voyagerui)
# Release packaging: the Qt libraries sit next to the program (<app>/bin/voyagercalc, <app>/lib), found without LD_LIBRARY_PATH.
option(VC_PORTABLE_RPATH "link voyagercalc with RUNPATH $ORIGIN/../lib (for the tarball)" OFF)
if(VC_PORTABLE_RPATH)
  set_target_properties(voyagercalc PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "$ORIGIN/../lib")
endif()

# --- tests -----------------------------------------------------------------------------------------------------
enable_testing()
function(vc_test name)
  add_executable(tst_${name} tests/tst_${name}.cpp)
  target_link_libraries(tst_${name} PRIVATE voyagerui Qt6::Test)
  target_compile_definitions(tst_${name} PRIVATE VC_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
  add_test(NAME ${name} COMMAND tst_${name})
  set_tests_properties(${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen:configfile=${CMAKE_CURRENT_SOURCE_DIR}/tests/offscreen-1920x1080.json")
  if(WIN32)
    # the tests are Windows programs: each is a console app so its output reaches the terminal (wine / the Windows VM)
    set_target_properties(tst_${name} PROPERTIES WIN32_EXECUTABLE OFF)
  endif()
endfunction()
set(VC_TESTS facemodel emulator widget models machine inspector analysis document link portusb pdf app selftest speed matrix manz calcactions layout pool206 programtext programedit programui triple152)
add_executable(test_layout206 core/tests/test_layout206.c)
target_link_libraries(test_layout206 PRIVATE voyagercore)
add_test(NAME layout206 COMMAND test_layout206)
add_executable(test_pool206_fw core/tests/test_pool206_fw.c)
target_link_libraries(test_pool206_fw PRIVATE voyagercore)
add_test(NAME pool206fw COMMAND test_pool206_fw)   # reads VC_FIRMWARE_DIR; skips without it
add_executable(test_flash_samba core/tests/test_flash_samba.c)
target_link_libraries(test_flash_samba PRIVATE voyagercore)
add_test(NAME flash_samba COMMAND test_flash_samba)
add_executable(test_triple152 core/tests/test_triple152.c)
target_link_libraries(test_triple152 PRIVATE voyagercore)
add_test(NAME core_triple152 COMMAND test_triple152)   # reads VC_FIRMWARE_DIR; catalogue checks always run
# inspect.c plus a stubbed dump: 15.2 listings longer than 896 bytes, no firmware needed
add_executable(test_prog15list core/tests/test_prog15list.c core/src/inspect.c)
target_include_directories(test_prog15list PRIVATE "${CORE_DIR}/include" "${CORE_DIR}/src")
if(NOT MSVC)
  target_link_libraries(test_prog15list PRIVATE m)
endif()
add_test(NAME prog15list COMMAND test_prog15list)
set_tests_properties(prog15list PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/core")
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND AND NOT CMAKE_CROSSCOMPILING)
  add_test(NAME convert16c COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_convert_16c_memory.py)   # tools/convert_16c_memory.py
endif()
if(NOT WIN32)
  list(APPEND VC_TESTS usb)            # hidraw / udev / sysfs: Linux only
endif()
list(APPEND VC_TESTS modules)
foreach(t ${VC_TESTS})
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/tst_${t}.cpp")
    vc_test(${t})
  endif()
endforeach()
