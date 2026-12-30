# Developing WakeDeck

WakeDeck builds on macOS with C++17, Objective-C++, the Xcode command line tools, CMake 3.21 or later and Qt 6.7 or later (Core, Network, Widgets and Test). Ninja is optional for local builds and required by the release script. The distribution target is Apple Silicon running macOS 13 or later.

## Build and run

```bash
brew install cmake ninja qt
git clone https://github.com/MattB4906/wakedeck.git
cd wakedeck
make
build/wakedeck-cli --version
build/wakedeck-cli wake --mac 00:00:5E:00:53:2A --to 192.168.1.255 --dry-run
```

The Makefile configures CMake on the first build. It builds `build/WakeDeck.app`, `build/wakedeck-cli`, the tests and a window screenshot tool. `make run ARGS="--help"` runs the CLI. See the [command-line reference](command-line.md) for all commands.

**`make run-app` opens the development app with your normal saved computers and preferences.** Hold Option while opening to skip Connect on Launch. Use the offscreen tests below for isolated checks. For CLI experiments, pass a disposable `--store` path to every profile command.

Use `make BUILD_DIR=/path/to/build` to keep build products outside the checkout. For another Qt installation, choose a fresh build directory and set `QT_PREFIX=/path/to/Qt/6.x/macos` on the same command. CMake caches its Qt paths. Local builds depend on the installed Qt frameworks and inherit their minimum system version.

### Inspect system integration

To run the bundled diagnostic without opening a window, use an absolute output path.

```bash
report_dir=$(mktemp -d /tmp/wakedeck-report.XXXXXX)
open -n -W build/WakeDeck.app --args --diagnose "$report_dir/report.txt"
cat "$report_dir/report.txt"
```

The app handles `--diagnose` before loading profiles or starting the countdown. The report lists the version, Qt platform, bundle ID, notification permission, Dock tile, URL scheme, Tailscale CLI path, backend state and peer count. It reads notification permission without asking for it and runs the local Tailscale status command when available. On the native platform, inspect `report.txt.dock.png` for the Dock progress drawing. Review the report for local paths and error text before sharing it.

## Test locally

Run the suite from the repository root after building. Use a temporary directory outside your home folder. Keep the `/tmp/` spelling shown here so path comparisons in the launcher tests match.

```bash
export TMPDIR=$(mktemp -d /tmp/wakedeck-tests.XXXXXX)
ctest --test-dir build -j 8 --output-on-failure
```

`make test` builds and runs the suite in parallel using the same job count as the build. Use `make test JOBS=1` for a serial run. With a custom build directory, pass it to both `make` and `ctest --test-dir`. Use `ctest --test-dir build -N` for the current inventory, or run just the affected groups.

```bash
ctest --test-dir build -R 'test_(engine|home_routes|wake_routes|readiness)$' --output-on-failure
ctest --test-dir build -R '^test_gui_' -j 6 --output-on-failure
QT_QPA_PLATFORM=offscreen build/wakedeck_window_shots "$TMPDIR/screens"
```

CTest divides `test_gui` into six processes with independent settings using `tests/run_part.sh`. The screenshot tool takes an optional name filter after the output directory. Review its images in light and dark mode, especially long names and narrow windows.

The launcher and GUI tests register temporary background-only apps with Launch Services. Each test unregisters its bundle before removing the folder. Run one checkout's full suite at a time to avoid overlapping fake agents. If a launch test fails, inspect the original output and repeat the failing group on its own.

| Test target | Main coverage |
|---|---|
| `test_core`, `test_loopback` | MAC parsing, 102-byte packet contents, port order, packet counts, simulated errors and UDP sent to a listener on `127.0.0.1`. |
| `test_engine` | TCP and Sunshine responses, XML, session outcomes, retries, timing, idle-sleep holds, Moonlight imports, link parsing and batch checks. |
| `test_wake_routes`, `test_home_routes` | Command lifetimes, simultaneous wake routes, partial sends, subnet forwarding and overlapping local networks. |
| `test_diagnose`, `test_readiness` | Tailscale status and pings, SSH helper text, pre-trip checks and guided wake outcomes. |
| `test_profiles`, `test_program_guard` | Versioned fixtures, validation, migration, backups, write conflicts, program approval and refusal before a run. |
| `test_records`, `test_app_diagnose` | Saved run records, update checks, controller integration and Windows script export. |
| `test_launcher` | Program resolution, fake application bundles, process ownership and exit observation. |
| `test_run_controller`, `test_after_play`, `test_play` | Actions, progress, countdowns, app and quality choices, client exit, network changes, sleep inference and automatic quit. |
| `test_setup`, `test_gui` | Setup and editing, menus, keyboard actions, store changes, links, Dock events, errors and offscreen window behavior. |
| `cli_test` | `tests/cli_test.sh` exercises the executable, temporary stores, dry runs, exit codes, interruptions and local test services. Some checks use Python 3 and `pmset`. |
| `pc_check_script` | Static checks on the bundled PowerShell source. Run it on Windows separately. |

New tests should use temporary stores, isolated `QSettings`, scripted collaborators from `tests/fake_run.h` and loopback addresses. The test tools can redirect Tailscale and Moonlight discovery using `WAKEDECK_TAILSCALE_CLI` and `WAKEDECK_MOONLIGHT_PLIST`. Keep real network calls, real wake commands and the owner's profiles out of automated tests.

## How a run works

The app and CLI share `wakedeck_engine`. The Mac app supplies widgets and system integrations through `wakedeck_ui`. The portable wake logic lives in `wakedeck_core`. CMake owns the targets, resources and version. The Makefile is the common entry point.

1. The caller loads the saved profile or parses direct options. `PlayChoice` applies any one-run app or quality selection to a copy. `ProgramGuard` checks the programs needed by the requested action before it starts and protects the real waker and launcher factories.
2. `Session` probes first. If the service is already ready, it skips waking. Otherwise it sends any configured wake request and keeps probing, or just waits when waking is disabled. Delivery of a packet and a service response are separate observations.
3. `MultiRouteWaker` can report a successful route while the second one is running. A slow backup command must leave the primary free to resend. `Session` uses its own wake clock to measure readiness. The current run's launch time and time spent answering a question do not contribute to that measurement.
4. For a Moonlight stream, Sunshine's current game ID can put the session in `Choosing`. The GUI releases the idle-sleep hold and waits for an answer with no time limit. After a long pause it rechecks the PC before opening Moonlight. The CLI reports another open app and continues with the requested one.
5. The launcher reports whether it started a new process or found a running copy. `RunController` watches the process WakeDeck owns. A client that closes within 20 seconds leaves the app open with an explanation. After a successful Connect, the optional check after playing can keep the app open for up to two minutes. Silence is evidence of probable sleep only when the Mac's connection is still usable.

Use typed `TimelineEvent` fields and `RunState` to drive presentation. Keep action availability in `RunController::actionsFor`. Supply asynchronous probes, wakers, launchers and Tailscale readers through factories. Finish once, return to the event loop before reporting completion from a start operation, and use `deleteLater()` when a collaborator finishes.

### Source map

| Location | Responsibility |
|---|---|
| `src/core/` | `MacAddress`, `MagicPacket`, `WakePlan`, `WakeSender` and `UdpSender` implement parsing, packet construction and delivery through `DatagramSink` in plain C++17. |
| `src/engine/Session.*`, `ServiceProbe.*`, `ProbeResult.*`, `BatchChecker.*` | The state machine, TCP and Sunshine checks, typed server data and parallel Check All. |
| `src/engine/QtWaker.*`, `CommandWaker.*`, `MultiRouteWaker.*`, `LocalNetworks.*` | Timed UDP delivery, process groups and command limits, route coordination and local IPv4 broadcast discovery. |
| `src/engine/Tailscale*.{h,cpp}`, `HomeRoutes.*`, `Explain.*`, `SshHelp.*` | Local tool discovery, status and ping interpretation, route coverage, diagnostic observations and validated SSH actions. |
| `src/engine/ReadinessCheck.*`, `WakeTest.*` | Read-only readiness results and a separate, explicitly requested real wake test with a follow-up check three minutes later. |
| `src/engine/ComputerSetup.*`, `ArpTable.*`, `Moonlight.*` | Discovery and matching, MAC suggestions, host IDs, saved pairing evidence and application lists. |
| `src/engine/Profile.*`, `ProfileStore.*`, `SafeFile.*`, `ArgumentText.*`, `ProgramApprovals.*`, `ProgramGuard.*` | Profile validation, write locks, atomic saves, program arguments and approvals. |
| `src/engine/TimingHistory.*`, `RunRecorder.*`, `RunLog.*` | Learned timing, conversion of session results into records and bounded recent runs. |
| `src/engine/PlayChoice.*`, `OpenApp.h`, `StreamArguments.*`, `ClientLauncher.*` | Temporary choices, the open-app question, Moonlight stream arguments and program resolution. |
| `src/engine/ProcessWatcher.*`, `AfterPlayCheck.*`, `AfterPlayWatch.*`, `MoonlightLog.*` | Process exits via kqueue, service checks after playing, network continuity and log discovery. |
| `src/engine/UrlCommand.*`, `UpdateChecker.*` | Shared `wakedeck://` parsing and formatting, and version comparison against published GitHub releases. |
| `src/app/main.cpp`, `MainWindow.*`, `window/` | Startup links, actions, menus, sidebar, run header, steps, details and explanations. `Diagnose.*` handles windowless diagnostics. |
| `src/app/RunController.*`, `RunControllerPlay.cpp`, `PlayPanel.*`, `WaitProgress.*` | Run and countdown state, one-step actions, badges, notifications, progress and client ownership. |
| `src/app/RunJournal.*`, `RunDialogs.*`, `UpdateService.*`, `PcCheckScript.*` | Recording and reviewing runs, readiness dialogs, opt-in daily update checks and script export. |
| `src/app/SetupAssistant.*`, `SetupPages.*`, `ProfileEditorDialog.*`, `CommandFields.*`, `QualitiesEditor.*` | The four-page assistant and the detailed editor. `ApprovalPrompt.*` handles program decisions and `StoreWatch.*` monitors external changes. |
| `src/mac/`, `src/app/SystemServices.*` | Objective-C++ adapters for Launch Services, NSWorkspace, IOKit idle-sleep assertions, notifications, Dock menus and progress. |
| `src/cli/` | `main.cpp` dispatches commands and handles the simple packet-only wake. `WakeCommand` handles saved and multi-route wakes. The remaining command files share flag parsing, saved-computer loading, play choices and interruption handling. |
| `examples/`, `tools/windows/`, `packaging/` | The bundled example profile, read-only Windows check, Info.plist template, icon source, license texts and release scripts. |

### Storage and compatibility

The default store lives under `~/Library/Application Support/WakeDeck/`. `ProfileStore` reads formats 1 and 2 with defaults for missing fields. Reading a valid store leaves the profile bytes alone. The first save over the older format preserves a byte-for-byte `profiles.v1-backup.json` or `profiles.v2-backup.json` and writes format 3. A newer unsupported format must be left intact. The store compares the on-disk contents with the version it loaded before committing a change. Handle `SaveConflict` by reloading and preserving the user's input.

`history.json` holds up to 20 wake times per computer. The usual time is the median of the last ten available samples. `runs.json` holds the latest 50 runs across computers. `approvals.json` records program and argument approvals independently of exported profiles. Existing settings keep the keys `connectOnLaunch`, `quitWhenClientCloses` and `notifyWhenReady`. Automatic update checks default to off.

## Make a release

Use the official Qt 6.11.3 macOS binaries for the macOS 13 deployment target. Run `sh packaging/get-qt.sh "$HOME/Library/Developer/WakeDeck-Qt"` once if needed. Install a Developer ID Application signing identity in the login keychain and store the notarization credentials with `xcrun notarytool store-credentials WakeDeckNotary`. Set `SIGN_IDENTITY` when more than one matching identity is present, or `NOTARY_PROFILE` to select another keychain profile.

Set the project version in `CMakeLists.txt` and check the changelog and CLI version assertions. Run the following from the repository root with a **dedicated disposable build directory**. The script recreates its build and staging folders.

```bash
export TMPDIR=$(mktemp -d /tmp/wakedeck-release.XXXXXX)
export QT_DIR="$HOME/Library/Developer/WakeDeck-Qt/Qt/6.11.3/macos"
export BUILD_DIR="$TMPDIR/package"
sh packaging/make-release.sh
cd "$BUILD_DIR/out"
shasum -a 256 -c WakeDeck-2.0.0.dmg.sha256
```

The script performs a clean arm64 Release build, runs CTest, stages the app and copies `wakedeck-cli` into `Contents/MacOS`. It deploys Qt with `macdeployqt`, checks for stray build-machine dependencies and checks the minimum macOS load commands of the bundled binaries. These checks complement a real launch on macOS 13.

It signs nested code first with hardened runtime and secure timestamps, verifies the app, submits it to Apple and staples the accepted ticket. It then builds the disk image with an Applications shortcut, signs and notarizes the image, staples its ticket and checks Gatekeeper's assessment. `SKIP_NOTARIZE=1` is for packaging tests only. A public release needs both the notarized DMG and its matching SHA-256 file. `OUT_DIR` can override the default output folder.

## Manual acceptance checks

Use a test computer you control, a disposable profile for deliberate failures and a copy of any earlier settings needed for a migration test.

1. Install from the disk image in Applications. Open normally, check the installed CLI version and confirm the bundled Windows script can be saved using **Help → Save Windows PC Check**.
2. Load an older setup in isolation. Compare all saved computer fields and timing samples, verify the launch and quit preferences, then save an unchanged profile in the editor. Compare the backup with the original bytes and reopen the saved profile in the CLI.
3. Try **Set Up a Computer** with Moonlight and Tailscale discovery, then manual entry. Check the home device, broadcast address, MAC, app choice and quality presets after reopening the editor.
4. Open **Run → Ready to Leave** on the home network and from a second network. Inspect the routes, expiry warnings and pairing evidence. Put the PC to sleep and use **Start wake test**. Confirm that the PC still answers after three minutes and that Moonlight stays closed.
5. Click **Connect** with the PC already ready, then with it asleep. Compare the timeline, wake count and timing in **Run → Recent Runs**. Repeat over the away network. Confirm the Dock progress and background notification during a wait. Let the Mac idle with the lid open through a long wait and check that normal idle sleep resumes afterward.
6. On the disposable profile, test a missing client, an ineffective wake route and an imported program awaiting approval. Verify the explanations and recovery actions. Check that a link cannot grant approval. Try a backup route independently of the first.
7. Test launch from the Dock, a copied Check link in Shortcuts and **File → Connect on Launch**. Cancel the countdown, skip it by holding Option on another launch and let it finish on a third. Open a link with WakeDeck closed to check that it takes precedence.
8. Try a different streaming app and quality for one run and check that the default survives. Leave another app running on the PC and exercise Resume, Open and Cancel. Save any work first.
9. Close Moonlight within 20 seconds, then repeat after a longer session. Try **Quit now**, **Keep WakeDeck open**, sleep inside the stream and loss of the Mac's connection. Check that a failed connection does not produce a confident sleep report. Test with **Quit When Client Closes** both on and off.
10. Check reordering and duplication, **Run → Check All Computers**, and a CLI change while the editor is open. Inspect keyboard navigation, VoiceOver, light and dark appearances and the 720×480 layout.
11. Try **Help → Check for Updates** against a live release. Keep automatic checks off unless testing the opt-in setting. Exercise Terminal SSH and the saved PowerShell script on suitable systems. The automated suite does not establish those real-world outcomes.
