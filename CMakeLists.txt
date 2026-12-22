cmake_minimum_required(VERSION 3.16)
project(eq-magician VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(EQM_BUILD_GUI "Build the GTK 3 GUI (eq-magician)" ON)
option(EQM_BUILD_TESTS "Build unit tests" ON)
option(EQM_WITH_PIPEWIRE "Native PipeWire audio backend (Linux)" ON)
option(EQM_WITH_PULSE "PulseAudio audio backend (Linux)" ON)
option(EQM_WITH_CURL "Download squig.link headphone databases (libcurl)" ON)
option(EQM_WITH_PORTAUDIO "PortAudio backend (Windows WASAPI, macOS CoreAudio; optional on Linux)" ON)

include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(FFTW3 REQUIRED IMPORTED_TARGET fftw3)
pkg_check_modules(SNDFILE REQUIRED IMPORTED_TARGET sndfile)
find_package(nlohmann_json 3 QUIET)
if(NOT nlohmann_json_FOUND)
  find_path(NLOHMANN_JSON_INCLUDE nlohmann/json.hpp REQUIRED)
endif()

if(MSVC)
  set(EQM_WARN /W3)
else()
  set(EQM_WARN -Wall -Wextra)
endif()

# Measurement and analysis engine (no GUI, no audio I/O).
add_library(eqmcore STATIC
  src/core/fft.cpp
  src/core/signal.cpp
  src/core/filters.cpp
  src/core/textutil.cpp
  src/core/calibration.cpp
  src/core/measurement.cpp
  src/core/analysis.cpp
  src/core/decay.cpp
  src/core/distortion.cpp
  src/core/stepped.cpp
  src/core/autoeq.cpp
  src/core/arith.cpp
  src/core/roomsim.cpp
  src/core/sweepproc.cpp
  src/core/io.cpp
  src/core/settings.cpp
  src/core/rta.cpp
  src/core/fetch.cpp
  src/core/headphones.cpp
)
target_include_directories(eqmcore PUBLIC src/core)
target_link_libraries(eqmcore PUBLIC PkgConfig::FFTW3 PkgConfig::SNDFILE Threads::Threads)
if(nlohmann_json_FOUND)
  target_link_libraries(eqmcore PRIVATE nlohmann_json::nlohmann_json)
else()
  target_include_directories(eqmcore SYSTEM PRIVATE ${NLOHMANN_JSON_INCLUDE})
endif()
target_compile_definitions(eqmcore PUBLIC _USE_MATH_DEFINES PRIVATE EQM_CORE_VERSION="${PROJECT_VERSION}")
if(EQM_WITH_CURL)
  pkg_check_modules(CURL QUIET IMPORTED_TARGET libcurl)
  if(CURL_FOUND)
    target_link_libraries(eqmcore PRIVATE PkgConfig::CURL)
    target_compile_definitions(eqmcore PRIVATE EQM_HAVE_CURL)
    message(STATUS "libcurl found: headphone databases can be downloaded")
  else()
    message(STATUS "libcurl not found: headphone databases only from local folders")
  endif()
endif()
target_compile_options(eqmcore PRIVATE ${EQM_WARN})

# Audio I/O backends.
add_library(eqmaudio STATIC
  src/audio/backend.cpp
  src/audio/sim.cpp
  src/audio/measure.cpp
)
target_include_directories(eqmaudio PUBLIC src/audio)
target_link_libraries(eqmaudio PUBLIC eqmcore)
target_compile_options(eqmaudio PRIVATE ${EQM_WARN})
set(EQM_BACKENDS "sim")
if(EQM_WITH_PIPEWIRE AND NOT WIN32 AND NOT APPLE)
  pkg_check_modules(PIPEWIRE QUIET IMPORTED_TARGET libpipewire-0.3)
  if(PIPEWIRE_FOUND)
    target_sources(eqmaudio PRIVATE src/audio/pipewire.cpp)
    target_link_libraries(eqmaudio PRIVATE PkgConfig::PIPEWIRE)
    target_compile_definitions(eqmaudio PRIVATE EQM_HAVE_PIPEWIRE)
    list(APPEND EQM_BACKENDS "pipewire")
  endif()
endif()
if(EQM_WITH_PULSE AND NOT WIN32 AND NOT APPLE)
  pkg_check_modules(PULSE QUIET IMPORTED_TARGET libpulse)
  if(PULSE_FOUND)
    target_sources(eqmaudio PRIVATE src/audio/pulse.cpp)
    target_link_libraries(eqmaudio PRIVATE PkgConfig::PULSE)
    target_compile_definitions(eqmaudio PRIVATE EQM_HAVE_PULSE)
    list(APPEND EQM_BACKENDS "pulse")
  endif()
endif()
if(EQM_WITH_PORTAUDIO)
  pkg_check_modules(PORTAUDIO QUIET IMPORTED_TARGET portaudio-2.0)
  if(PORTAUDIO_FOUND)
    target_sources(eqmaudio PRIVATE src/audio/portaudio.cpp)
    target_link_libraries(eqmaudio PRIVATE PkgConfig::PORTAUDIO)
    target_compile_definitions(eqmaudio PRIVATE EQM_HAVE_PORTAUDIO)
    list(APPEND EQM_BACKENDS "portaudio")
  endif()
endif()
message(STATUS "Audio backends: ${EQM_BACKENDS}")

add_executable(eqmctl src/cli/main.cpp)
target_link_libraries(eqmctl PRIVATE eqmaudio)
target_compile_definitions(eqmctl PRIVATE EQM_VERSION="${PROJECT_VERSION}")
target_compile_options(eqmctl PRIVATE ${EQM_WARN})
install(TARGETS eqmctl RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES completions/eqmctl.bash DESTINATION ${CMAKE_INSTALL_DATADIR}/bash-completion/completions RENAME eqmctl)
install(FILES completions/_eqmctl DESTINATION ${CMAKE_INSTALL_DATADIR}/zsh/site-functions)
install(FILES completions/eqmctl.fish DESTINATION ${CMAKE_INSTALL_DATADIR}/fish/vendor_completions.d)

if(EQM_BUILD_GUI)
  pkg_check_modules(GTK3 QUIET IMPORTED_TARGET gtk+-3.0)
  if(GTK3_FOUND)
    add_executable(eq-magician WIN32
      src/gui/main.cpp
      src/gui/widgets.cpp
      src/gui/plot.cpp
      src/gui/views.cpp
      src/gui/measure_dialog.cpp
      src/gui/prefs.cpp
      src/gui/live.cpp
      src/gui/eq_window.cpp
      src/gui/tools.cpp
      src/gui/screenshots.cpp
      src/gui/hp_window.cpp
      src/gui/selftest.cpp
    )
    target_link_libraries(eq-magician PRIVATE eqmaudio PkgConfig::GTK3)
    target_compile_definitions(eq-magician PRIVATE EQM_VERSION="${PROJECT_VERSION}")
    target_compile_options(eq-magician PRIVATE ${EQM_WARN})
    if(MSVC)
      # WIN32 subsystem without a console, but keep main() as the entry point.
      target_link_options(eq-magician PRIVATE /ENTRY:mainCRTStartup)
    endif()
    install(TARGETS eq-magician RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    message(STATUS "GTK 3 found: building eq-magician")
  else()
    message(STATUS "GTK 3 not found: skipping the GUI")
  endif()
endif()

if(EQM_BUILD_TESTS)
  enable_testing()
  add_executable(eqmtests tests/test_main.cpp)
  target_link_libraries(eqmtests PRIVATE eqmaudio)
  target_compile_definitions(eqmtests PRIVATE EQM_TEST_TMP="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME eqmtests COMMAND eqmtests)
  # The real stream code, through a null sink in a private PipeWire that knows no hardware. Skipped (77) where
  # PipeWire is not installed. One at a time: each starts its own daemons.
  if(UNIX AND NOT APPLE)
    foreach(backend pipewire pulse)
      string(TOUPPER ${backend} BACKEND)
      if(${BACKEND}_FOUND)
        add_test(NAME loopback-${backend}
                 COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/loopback-test.sh ${backend} $<TARGET_FILE:eqmctl>)
        set_tests_properties(loopback-${backend} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 RUN_SERIAL TRUE)
      endif()
    endforeach()
  endif()
  if(TARGET eq-magician)
    # Clicks through the GUI offscreen against the simulated audio backend (skipped without a display).
    add_test(NAME eq-magician-selftest COMMAND eq-magician --self-test ${CMAKE_CURRENT_BINARY_DIR}/selftest)
    set_tests_properties(eq-magician-selftest PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  endif()
endif()

if(UNIX AND NOT APPLE)
  install(FILES packaging/eq-magician.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
  install(FILES completions/eq-magician.bash DESTINATION ${CMAKE_INSTALL_DATADIR}/bash-completion/completions RENAME eq-magician)
  install(FILES completions/_eq-magician DESTINATION ${CMAKE_INSTALL_DATADIR}/zsh/site-functions)
  install(FILES completions/eq-magician.fish DESTINATION ${CMAKE_INSTALL_DATADIR}/fish/vendor_completions.d)
  install(DIRECTORY packaging/icons/ DESTINATION ${CMAKE_INSTALL_DATADIR}/icons)
endif()
