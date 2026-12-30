cmake_minimum_required(VERSION 3.21)

project(WakeDeck VERSION 2.0.0 LANGUAGES CXX)
set(WAKEDECK_VERSION_STRING "${PROJECT_VERSION}")  # the one place the version is written

# The release script sets CMAKE_OSX_DEPLOYMENT_TARGET to 13.0 and builds against
# Qt's official binaries, which run on macOS 13. A development build against
# Homebrew's Qt only runs on the macOS version Homebrew built Qt for.
if(CMAKE_OSX_DEPLOYMENT_TARGET)
  set(WAKEDECK_MIN_MACOS "${CMAKE_OSX_DEPLOYMENT_TARGET}")
else()
  set(WAKEDECK_MIN_MACOS "13.0")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT APPLE)
  message(FATAL_ERROR "WakeDeck builds on macOS only for now: the client launcher uses Launch Services and NSWorkspace.")
endif()
enable_language(OBJCXX)
set(CMAKE_OBJCXX_STANDARD 17)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
add_compile_options(-Wall -Wextra -pedantic)

# 6.7 or later: QNetworkRequest::setTransferTimeout(std::chrono) and qt_standard_project_setup.
find_package(Qt6 6.7 REQUIRED COMPONENTS Core Network Widgets Test)
qt_standard_project_setup()

# Core: the portable wake logic. Plain C++17, no Qt. This is what Milestone 1 shipped.
add_library(wakedeck_core STATIC
  src/core/MacAddress.h
  src/core/MacAddress.cpp
  src/core/MagicPacket.h
  src/core/MagicPacket.cpp
  src/core/WakePlan.h
  src/core/WakePlan.cpp
  src/core/UdpSender.h
  src/core/UdpSender.cpp
  src/core/WakeSender.h
  src/core/WakeSender.cpp)
target_include_directories(wakedeck_core PUBLIC src)

# Engine: readiness probes and the Wake & Connect session, on Qt Core and Qt Network.
add_library(wakedeck_engine STATIC
  src/engine/ProbeResult.h
  src/engine/ProbeResult.cpp
  src/engine/ServiceProbe.h
  src/engine/ServiceProbe.cpp
  src/engine/QtWaker.h
  src/engine/QtWaker.cpp
  src/engine/LocalNetworks.h
  src/engine/LocalNetworks.cpp
  src/engine/Explain.h
  src/engine/Explain.cpp
  src/engine/Session.h
  src/engine/Session.cpp
  src/engine/Tailscale.h
  src/engine/Tailscale.cpp
  src/engine/TailscaleTool.h
  src/engine/TailscaleTool.cpp
  src/engine/TailscalePinger.h
  src/engine/TailscalePinger.cpp
  src/engine/TailscaleWatch.h
  src/engine/TailscaleWatch.cpp
  src/engine/SshHelp.h
  src/engine/SshHelp.cpp
  src/engine/RunRecorder.h
  src/engine/RunRecorder.cpp
  src/engine/ReadinessCheck.h
  src/engine/ReadinessCheck.cpp
  src/engine/WakeTest.h
  src/engine/WakeTest.cpp
  src/engine/TimingHistory.h
  src/engine/TimingHistory.cpp
  src/engine/Profile.h
  src/engine/Profile.cpp
  src/engine/ProfileStore.h
  src/engine/ProfileStore.cpp
  src/engine/ProgramUse.h
  src/engine/ProgramGuard.h
  src/engine/ProgramGuard.cpp
  src/engine/HomeRoutes.h
  src/engine/HomeRoutes.cpp
  src/engine/ProgramApprovals.h
  src/engine/ProgramApprovals.cpp
  src/engine/ArgumentText.h
  src/engine/ArgumentText.cpp
  src/engine/SafeFile.h
  src/engine/SafeFile.cpp
  src/engine/Moonlight.h
  src/engine/Moonlight.cpp
  src/engine/ArpTable.h
  src/engine/ArpTable.cpp
  src/engine/ComputerSetup.h
  src/engine/ComputerSetup.cpp
  src/engine/BatchChecker.h
  src/engine/BatchChecker.cpp
  src/engine/AppLocator.h
  src/engine/ClientLauncher.h
  src/engine/ClientLauncher.cpp
  src/engine/ProcessWatcher.h
  src/engine/ProcessWatcher.cpp
  src/engine/KeepAwake.h
  src/engine/UrlCommand.h
  src/engine/UrlCommand.cpp
  src/engine/CommandWaker.h
  src/engine/CommandWaker.cpp
  src/engine/MultiRouteWaker.h
  src/engine/MultiRouteWaker.cpp
  src/engine/AfterPlayCheck.h
  src/engine/AfterPlayCheck.cpp
  src/engine/AfterPlayWatch.h
  src/engine/AfterPlayWatch.cpp
  src/engine/OpenApp.h
  src/engine/PlayChoice.h
  src/engine/PlayChoice.cpp
  src/engine/StreamArguments.h
  src/engine/StreamArguments.cpp
  src/engine/MoonlightLog.h
  src/engine/MoonlightLog.cpp
  src/engine/RunLog.h
  src/engine/RunLog.cpp
  src/engine/UpdateChecker.h
  src/engine/UpdateChecker.cpp
  src/mac/AppLocator.mm
  src/mac/KeepAwake.mm)
set_source_files_properties(src/mac/AppLocator.mm src/mac/KeepAwake.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_link_libraries(wakedeck_engine PUBLIC wakedeck_core Qt6::Core Qt6::Network "-framework AppKit" "-framework IOKit")

add_executable(wakedeck-cli
  src/cli/main.cpp
  src/cli/Flags.h
  src/cli/Flags.cpp
  src/cli/Interrupt.h
  src/cli/Interrupt.cpp
  src/cli/SavedComputer.h
  src/cli/SavedComputer.cpp
  src/cli/WakeCommand.h
  src/cli/WakeCommand.cpp
  src/cli/SessionFlags.h
  src/cli/SessionFlags.cpp
  src/cli/ConnectCommand.h
  src/cli/ConnectCommand.cpp
  src/cli/ProfileCommand.h
  src/cli/ProfileCommand.cpp
  src/cli/LaunchCommand.h
  src/cli/LaunchCommand.cpp
  src/cli/ReadyCommand.h
  src/cli/ReadyCommand.cpp
  src/cli/PlayFlags.h
  src/cli/PlayFlags.cpp)
target_link_libraries(wakedeck-cli PRIVATE wakedeck_engine)
target_compile_definitions(wakedeck-cli PRIVATE WAKEDECK_VERSION="${WAKEDECK_VERSION_STRING}")

# The application: the window code is a library so the GUI tests can link it too.
add_library(wakedeck_ui STATIC
  src/app/MainWindow.h
  src/app/MainWindow.cpp
  src/app/ApprovalPrompt.h
  src/app/ApprovalPrompt.cpp
  src/app/RunController.h
  src/app/RunController.cpp
  src/app/RunJournal.h
  src/app/RunJournal.cpp
  src/app/UpdateService.h
  src/app/UpdateService.cpp
  src/app/RunDialogs.cpp
  src/app/RunDialogs.h
  src/app/PcCheckScript.h
  src/app/PcCheckScript.cpp
  src/app/RunControllerPlay.cpp
  src/app/PlayPanel.h
  src/app/PlayPanel.cpp
  src/app/ProfileEditorDialog.h
  src/app/ProfileEditorDialog.cpp
  src/app/StoreWatch.h
  src/app/StoreWatch.cpp
  src/app/CommandFields.h
  src/app/CommandFields.cpp
  src/app/QualitiesEditor.h
  src/app/QualitiesEditor.cpp
  src/app/SetupAssistant.h
  src/app/SetupAssistant.cpp
  src/app/SetupPages.h
  src/app/SetupPages.cpp
  src/app/SystemServices.h
  src/app/SystemServices.cpp
  src/app/WaitProgress.h
  src/app/WaitProgress.cpp
  src/app/Diagnose.h
  src/app/Diagnose.cpp
  src/app/UrlCommand.h
  src/app/window/Buttons.h
  src/app/window/Buttons.cpp
  src/app/window/ComputerListPanel.h
  src/app/window/ComputerListPanel.cpp
  src/app/window/DetailsView.h
  src/app/window/DetailsView.cpp
  src/app/window/ExplanationPanel.h
  src/app/window/ExplanationPanel.cpp
  src/app/window/FlowRow.h
  src/app/window/FlowRow.cpp
  src/app/window/Look.h
  src/app/window/Look.cpp
  src/app/window/Outside.h
  src/app/window/Outside.cpp
  src/app/window/QuestionPanel.h
  src/app/window/QuestionPanel.cpp
  src/app/window/RunHeader.h
  src/app/window/RunHeader.cpp
  src/app/window/StateWords.h
  src/app/window/StateWords.cpp
  src/app/window/StepsView.h
  src/app/window/StepsView.cpp
  src/app/window/WelcomeView.h
  src/app/window/WelcomeView.cpp
  src/app/window/WhatHappened.h
  src/app/window/WhatHappened.cpp
  src/app/window/PanelAction.h
  src/mac/SystemServices.mm)
target_include_directories(wakedeck_ui PUBLIC src)
target_link_libraries(wakedeck_ui PUBLIC wakedeck_engine Qt6::Widgets)
# The "ready" notification and the Dock progress (src/mac/SystemServices.mm).
set_source_files_properties(src/mac/SystemServices.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_link_libraries(wakedeck_ui PUBLIC "-framework AppKit" "-framework UserNotifications")

set(WAKEDECK_ICON ${CMAKE_CURRENT_SOURCE_DIR}/packaging/icon/WakeDeck.icns)
set_source_files_properties(${WAKEDECK_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
# The Qt licence texts and notice travel inside the app (LGPL v3, section 4).
set(WAKEDECK_LICENSES
  ${CMAKE_CURRENT_SOURCE_DIR}/LICENSE
  ${CMAKE_CURRENT_SOURCE_DIR}/packaging/licenses/THIRD-PARTY-NOTICES.txt
  ${CMAKE_CURRENT_SOURCE_DIR}/packaging/licenses/LGPL-3.0.txt
  ${CMAKE_CURRENT_SOURCE_DIR}/packaging/licenses/GPL-3.0.txt)
set_source_files_properties(${WAKEDECK_LICENSES} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/Licenses)
# The script the user copies to the gaming PC.
set(WAKEDECK_PC_CHECK ${CMAKE_CURRENT_SOURCE_DIR}/tools/windows/WakeDeck-PC-Check.ps1)
set_source_files_properties(${WAKEDECK_PC_CHECK} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/Windows)
qt_add_executable(WakeDeck MACOSX_BUNDLE src/app/main.cpp ${WAKEDECK_ICON} ${WAKEDECK_LICENSES} ${WAKEDECK_PC_CHECK})
qt_add_resources(WakeDeck "wakedeck_examples" PREFIX "/examples" BASE "examples" FILES examples/example-profile.json)
target_link_libraries(WakeDeck PRIVATE wakedeck_ui)
target_compile_definitions(WakeDeck PRIVATE WAKEDECK_VERSION="${WAKEDECK_VERSION_STRING}")
set_target_properties(WakeDeck PROPERTIES
  OUTPUT_NAME "WakeDeck"
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/packaging/Info.plist.in"
  MACOSX_BUNDLE_ICON_FILE "WakeDeck.icns"
  MACOSX_BUNDLE_BUNDLE_NAME "WakeDeck"
  MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.MattB4906.WakeDeck"
  MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
  MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
  MACOSX_BUNDLE_COPYRIGHT "MIT License. Uses the Qt framework (LGPL v3).")

enable_testing()

add_executable(test_core tests/test_core.cpp)
target_link_libraries(test_core PRIVATE wakedeck_core)
add_test(NAME test_core COMMAND test_core)

add_executable(test_loopback tests/test_loopback.cpp)
target_link_libraries(test_loopback PRIVATE wakedeck_core)
add_test(NAME test_loopback COMMAND test_loopback)

add_executable(test_engine tests/test_engine.cpp)
target_link_libraries(test_engine PRIVATE wakedeck_engine Qt6::Test)
add_test(NAME test_engine COMMAND test_engine)

add_executable(test_wake_routes tests/test_wake_routes.cpp)
target_link_libraries(test_wake_routes PRIVATE wakedeck_engine Qt6::Test)
add_test(NAME test_wake_routes COMMAND test_wake_routes)

add_executable(test_diagnose tests/test_diagnose.cpp)
target_link_libraries(test_diagnose PRIVATE wakedeck_engine Qt6::Test)
add_test(NAME test_diagnose COMMAND test_diagnose)

add_executable(test_readiness tests/test_readiness.cpp)
target_link_libraries(test_readiness PRIVATE wakedeck_engine Qt6::Test)
add_test(NAME test_readiness COMMAND test_readiness)
add_executable(test_home_routes tests/test_home_routes.cpp)
target_link_libraries(test_home_routes PRIVATE wakedeck_engine Qt6::Test)
add_test(NAME test_home_routes COMMAND test_home_routes)

add_executable(test_after_play tests/test_after_play.cpp)
target_link_libraries(test_after_play PRIVATE wakedeck_engine Qt6::Test)
add_test(NAME test_after_play COMMAND test_after_play)

add_executable(test_play tests/test_play.cpp)
target_link_libraries(test_play PRIVATE wakedeck_ui Qt6::Test)
add_test(NAME test_play COMMAND test_play)
set_tests_properties(test_play PROPERTIES COST 45 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(test_records tests/test_records.cpp)
target_link_libraries(test_records PRIVATE wakedeck_engine Qt6::Test)
add_test(NAME test_records COMMAND test_records)

add_executable(test_profiles tests/test_profiles.cpp)
target_link_libraries(test_profiles PRIVATE wakedeck_engine Qt6::Test)
target_compile_definitions(test_profiles PRIVATE WAKEDECK_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/examples"
  WAKEDECK_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
add_test(NAME test_profiles COMMAND test_profiles)

# A windowless AppKit process that test_launcher wraps in a background-only
# bundle, so the open path can be tried without any visible application.
add_executable(wakedeck_fake_agent tests/fake_agent.mm)
set_source_files_properties(tests/fake_agent.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_link_libraries(wakedeck_fake_agent PRIVATE "-framework AppKit")

add_executable(test_launcher tests/test_launcher.cpp)
target_link_libraries(test_launcher PRIVATE wakedeck_engine Qt6::Test)
add_dependencies(test_launcher wakedeck_fake_agent)
target_compile_definitions(test_launcher PRIVATE WAKEDECK_FAKE_AGENT="$<TARGET_FILE:wakedeck_fake_agent>")
add_test(NAME test_launcher COMMAND test_launcher)

# The run logic on its own: no window, no widgets.
add_executable(test_run_controller tests/test_run_controller.cpp)
target_link_libraries(test_run_controller PRIVATE wakedeck_ui Qt6::Test)
add_test(NAME test_run_controller COMMAND test_run_controller)

# What the app adds to diagnosis and records, also without a window.
add_executable(test_app_diagnose tests/test_app_diagnose.cpp)
target_link_libraries(test_app_diagnose PRIVATE wakedeck_ui Qt6::Test)
target_compile_definitions(test_app_diagnose PRIVATE WAKEDECK_PC_CHECK_SCRIPT="${WAKEDECK_PC_CHECK}")
add_test(NAME test_app_diagnose COMMAND test_app_diagnose)
# Programs that need approval, from the engine to the window.
add_executable(test_program_guard tests/test_program_guard.cpp)
target_link_libraries(test_program_guard PRIVATE wakedeck_ui Qt6::Test)
add_test(NAME test_program_guard COMMAND test_program_guard)
set_tests_properties(test_program_guard PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(test_gui tests/test_gui.cpp)
qt_add_resources(test_gui "wakedeck_examples_test" PREFIX "/examples" BASE "examples" FILES examples/example-profile.json)
target_link_libraries(test_gui PRIVATE wakedeck_ui Qt6::Test)
add_dependencies(test_gui wakedeck_fake_agent)
target_compile_definitions(test_gui PRIVATE WAKEDECK_FAKE_AGENT="$<TARGET_FILE:wakedeck_fake_agent>")
# In parts that ctest can run side by side; each process has settings of its own.
set(WAKEDECK_GUI_TEST_PARTS 6)
math(EXPR last_part "${WAKEDECK_GUI_TEST_PARTS} - 1")
foreach(part RANGE ${last_part})
  add_test(NAME test_gui_${part}
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_part.sh $<TARGET_FILE:test_gui> ${part} ${WAKEDECK_GUI_TEST_PARTS})
  set_tests_properties(test_gui_${part} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endforeach()

# Not a test: draws the window's typical states into PNG files to look at.
add_executable(wakedeck_window_shots tests/window_shots.cpp)
target_link_libraries(wakedeck_window_shots PRIVATE wakedeck_ui Qt6::Test)
# The setup assistant, the editor's newer fields and the thinking behind them.
add_executable(test_setup tests/test_setup.cpp)
target_link_libraries(test_setup PRIVATE wakedeck_ui Qt6::Test)
add_test(NAME test_setup COMMAND test_setup)
set_tests_properties(test_setup PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_test(NAME cli_test
  COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_test.sh $<TARGET_FILE:wakedeck-cli>)

set_tests_properties(cli_test PROPERTIES COST 35)

# The script for the gaming PC cannot run here; this checks its text.
add_test(NAME pc_check_script
  COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/pc_check_script.sh
          ${CMAKE_CURRENT_SOURCE_DIR}/tools/windows/WakeDeck-PC-Check.ps1)
