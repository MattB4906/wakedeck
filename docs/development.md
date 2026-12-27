# Development

## Build and run

Requirements: macOS 13 or later with the Xcode Command Line Tools, CMake 3.21 or later, Qt 6.7 or later (Core, Network, Widgets, Test) and optionally Ninja. With Homebrew:

```bash
brew install cmake ninja qt
```

Then `make` does the rest. The Makefile finds Homebrew's tools even when they are not on your PATH yet.

```bash
git clone https://github.com/MattB4906/wakedeck.git
cd wakedeck
make                # configures CMake the first time, then builds build/WakeDeck.app, build/wakedeck-cli and the tests
make run-app        # opens the app
make test           # runs every test through ctest
make run ARGS="wake --mac 00:00:5E:00:53:2A --to 192.168.1.255 --dry-run"
```

To see what the app itself sees of the system, start it in its windowless diagnose mode: `open -n -W build/WakeDeck.app --args --diagnose /tmp/wakedeck-diagnose.txt` (an absolute path; `open` starts the app as Finder would). It writes `version=`, `platform=`, `bundleId=`, `notifications=` (`authorized`, `denied`, `notDetermined` or `unavailable`, read without asking for permission), `dockTile=`, `tailscaleCli=` (the tool's path or `not found`), `tailscaleState=` (for example `Running`, or `error: ` and the reason) and `tailscalePeers=` (how many devices Tailscale lists; never a name or an address) lines, draws the Dock progress at 40 % into `/tmp/wakedeck-diagnose.txt.dock.png`, and exits; it touches no profile and no setting.

Qt installed elsewhere: `make QT_PREFIX=/path/to/Qt/6.x/macos`. Another build directory: `make BUILD_DIR=/path/outside/the/repo`. The app built this way is unsigned and links the Qt frameworks from your Qt installation; it is for development on your own Mac.

## Making a release

The disk image is built against Qt's official binaries, not Homebrew's: Homebrew builds Qt for the macOS version it runs on, while Qt 6.11.3's official binaries run on macOS 13.0. Qt 6.12's official binaries need macOS 14.4, so 6.11.3 is the newest that keeps the macOS 13 promise. The maintainer needs, once: a **Developer ID Application** certificate in the login keychain, created by the Apple Developer account holder, and notarization credentials stored with `xcrun notarytool store-credentials WakeDeckNotary`.

```bash
sh packaging/get-qt.sh "$HOME/Library/Developer/WakeDeck-Qt"   # about 1.4 GB, outside iCloud
make release QT_DIR="$HOME/Library/Developer/WakeDeck-Qt/Qt/6.11.3/macos"
```

`make-release.sh` configures a fresh Release build for macOS 13.0 and Apple Silicon, runs every test against it, copies the app and the command-line tool into a staging folder, lets `macdeployqt` copy the Qt frameworks and plug-ins into the bundle, and fails if any library still points outside the bundle or any binary needs a newer macOS than 13.0. It signs every library, framework and executable from the inside out with the hardened runtime and a secure timestamp, submits the app to Apple's notary service and staples the ticket, builds the disk image with an Applications shortcut, signs it, notarizes and staples it too, and finally asks Gatekeeper for its verdict on both. The signing identity is read from the keychain and the notarization credentials stay there, so nothing personal enters the repository. `SKIP_NOTARIZE=1` makes a signed image without contacting Apple, and `ARCHS="arm64;x86_64"` builds a universal app, untested on Intel Macs so far.

## Tests

`make test` runs seven tests through ctest. The Qt Test counts exclude setup and cleanup. A data-driven function counts once under functions and once per data row under cases. The other three suites count individual checks.

- `test_core` (66 checks): MAC parsing, packet layout including the full hex dump decoded back, port-list parsing, plan order, `sendWake` through a recording sink including a simulated failing port, numeric address resolution. No sockets, no name lookups. For 1.4.1: the same 66 checks exercise the wake packet and plan.
- `test_loopback` (25 checks): a UDP listener on `127.0.0.1` receives three packets from the real `UdpSender` and checks every byte; then descriptor creation is blocked for a moment to check that a sender which cannot open its socket says so. For 1.4.1: the same 25 checks cover the UDP sender.
- `test_engine` (82 test functions, 89 cases, Qt Test): Sunshine reply parsing; the TCP and Sunshine probes against servers on `127.0.0.1`, including a fake Sunshine, a wrong service, an HTTP error and a silent server; the waker over loopback; the session with scripted fakes through every outcome; the explanation text, durations and the Tailscale heuristic. For 1.2.0: the choice of broadcast addresses from synthetic interfaces; real interface reading; the waker with local network broadcasts; resends at the interval that stop at ready, at the time limit and on cancel; Tailscale parser and reader fakes; learned timing in the session. For 1.3.0: `preferredTailscaleHost` formatting rules; `readMoonlightSettings` and `readMoonlightFile` parsing binary 6-byte and string MAC addresses, address priority, Moonlight application launch modes, `hostsbackup` fallback, and ini files; `BatchChecker` asynchronous multi-profile runs, empty profile handling, and timeout overrides. For 1.4.0: Moonlight app matching and fallback, and idle-sleep hold lifetime across readiness, timeout, failure, cancellation and an extended wait. For 1.4.1: `parseUrlAction`, `urlActionName`, and `formatWakeDeckUrl`/`parseWakeDeckUrl` round-trip in `wakedeck_engine`.
- `test_profiles` (38 test functions, one of them with 39 data rows, so 76 test cases, Qt Test): the JSON round trip, defaults, 39 invalid inputs each rejected by field name, the shipped example, and the store's save, load and recovery paths in a temporary folder. For 1.2.0: a version 1 profile and store loading with new defaults, version 2 round trip with local networks and resend bounds, version 3 store refusal, and timing history persistence. For 1.3.0: `suggestedDuplicateName` generating collision-free names; `moveProfile` reordering profiles while maintaining bounds and relative order. For 1.4.1: the same profile cases cover version 2 and its compatibility rules.
- `test_launcher` (26 test functions, Qt Test): Launch Services lookups, a fake `.app` bundle in a temporary folder, `resolveLaunch` for every client kind including relative paths, launches of `/usr/bin/true` with its process id reported and of the fake bundle's script, the fake bundle opened through the system, a completion skipped for a deleted caller, and the session's launch step; a background-only fake agent opened through the system, whose new process is reported and watched until it ends, while a second open of the running copy reports no new process but names the running one; and the process watcher on `/bin/sleep 1`, on a process already gone, and stopped or destroyed before the exit. No window ever appears. For 1.4.0: a fake bundle is visible in Launch Services after opening and is gone when its guard is destroyed, and the temporary-folder check rejects paths under the home folder.
- `test_gui` (92 test functions, 115 cases, Qt Test, offscreen platform): the window with an empty store, with saved computers, adding, removing and reloading, **Load Example** from the bundled resource, a corrupt store kept as a warning for the user, a failed save leaving list and memory in step; **Wake & Connect** clicked for real on a laid-out window with fake probes, wakers and launchers; **Quit When Client Closes**; **Notify When Ready**; progress in window and on Dock icon; and `--diagnose`. For 1.3.0: `parseWakeDeckUrl` URL parsing; `openUrl` handling connect, check, wake, and open actions with busy refusal and invalid configuration checks; `FakeDockMenu` verifying state and signal tracking; `updateProfile` in-place list order preservation on rename; `duplicateProfile` and `moveCurrentProfile` actions; refused store safety; Tailscale peer picker in the editor; Moonlight import dialog and host creation; `checkAllComputers` batch checking in the window with timeline updates and sidebar badges; and `--diagnose` reporting `urlScheme=wakedeck`. For 1.3.1: `quitActionAndMenuRoles` verifying macOS menu role assignments, `Cmd+Q` shortcut, and clean run cancellation on quit; and `editingRenamingAndDeletingClearCheckAllBadges` verifying stale badge clearing across profile edits, renames, and deletions. For 1.4.0: Connect on Launch countdown and mark persistence, visible cancellation when another action starts, and Option and link priority including a refused link. Other checks cover copied links and menu roles, the Moonlight app picker's recovery after a failed read, and release of the idle-sleep hold when the window closes mid-run. For 1.4.1: menu roles and synchronized **File**/**Run**/sidebar button states across empty stores, selection capabilities, Connect-on-Launch countdown, single steps, active sessions, and refused stores; exact Connect-on-Launch canonical casing on `addProfile` and `importMoonlightHosts` replacement; and Tailscale/Moonlight picker error cleanup without clearing **Test check** or **Find client** output.
- `tests/cli_test.sh` (248 checks): usage errors, help and `--dry-run` output of every command; profiles with every local network and a resend interval, a version 1 store kept once as `profiles.v1-backup.json` and a version 3 store refused untouched; the `profile` command against a temporary store; `launch` with `/usr/bin/true` and `/bin/echo`; and, when `python3` is available to open ports, end-to-end runs of `check`, `connect`, `connect --profile` and `connect` with a custom client against closed and open loopback ports. For 1.3.0: version string 1.3.0; `profile duplicate` auto-naming and collision handling; `profile move` with `top`, `bottom`, and numeric indices; `profile import-moonlight` dry-run, skipping, replacing, and untouched store on skip; `check` argument exclusivity; loopback tests for `check --profile` and `check --all`. For 1.4.0: three `pmset` checks confirm the idle-sleep assertion during a loopback wait, that it leaves display sleep available, and that the assertion is gone after exit. For 1.4.1: version string `1.4.1`, `profile link` canonical casing and query-form URL generation across `connect`/`check`/`wake`/`open`, capability refusals (`wake` off / no client), unknown profile exit 2, and strict usage rejection of unrelated flags.

The launcher and GUI suites create temporary test bundles in the system temporary folder. They unregister each bundle from Launch Services before its folder is deleted. Both suites reject a temporary folder under the home directory, where macOS can retain an icon after the folder is gone.

Not covered automatically: a real notification and the real Dock icon (the tests use fakes and never reach the notification center; `--diagnose` checks the permission state and draws the Dock picture), opening a real graphical application such as Moonlight, WakeDeck quitting for real when such a client closes (the tests replace the quit with a hook), the look of the window on a real screen, the plain TCP check's own *timed out* path, the *unreachable* and *name not resolved* classifications of the real probes, and a real wake reaching a real PC; for 1.2.0, a wake request actually sent to this Mac's local networks (the tests read the interface list but send only to `127.0.0.1`) and a resend at its real interval of seconds from the app or the command line (the engine and window tests use milliseconds); Tailscale's real tool (the tests use fake ones; `--diagnose` shows whether the signed app can run it), and "Taking longer than usual" at its real threshold of 20 seconds or more. The author has run the full flow against a real PC from the command line: wake over Wake-on-LAN, Sunshine answering over Tailscale 26 seconds later.

For 1.4.0, manual checks cover the real Option key at launch, opening a `wakedeck://` link while WakeDeck is closed, using a copied link in a Shortcut, the picker with your own Moonlight setup, and the Mac staying awake through a real wait.

The release script adds its own checks: the same seven tests against a fresh release build, no library linking outside the bundle, every binary running on macOS 13.0, a strict deep signature check, Apple's notarization verdict for the app and for the disk image, stapled tickets validated, and Gatekeeper's assessment of both.

### Acceptance test

A release is ready when a second person can do the following on their own Mac, with only the disk image and this README, without opening Terminal or editing any file:

1. Install WakeDeck by dragging it to Applications, and open it without any security workaround.
2. Add their own computer in the editor in a few minutes, with the three Test buttons all answering.
3. With the computer asleep, click **Wake & Connect** and see "Wake request: sent", then "Service: ready", then the client opening.
4. With the computer already awake, see the client open within a few seconds and the timeline say no wake was needed.
5. With a deliberately wrong MAC address, see the wake request reported as sent and the service as timed out, with a **What happened** explanation instead of a success.
6. With the client moved away, see **Locate client…** offered and working.
7. Export the profile and find nothing secret in it.
8. With the computer asleep, switch to another application after **Wake & Connect**: see the bar on the Dock icon, then one notification when the computer is ready; the timeline shows "Wake request sent again" lines while waiting.
9. After two or three wakes, see "Usually ready about …" or "Last time: …" after the wake request, and the bar's text use that time.
10. With a Tailscale host and Tailscale switched off on the Mac, see the run stop at once with "Tailscale is not connected on this Mac"; with it on, see what Tailscale shows about the computer.
11. Right-click WakeDeck's Dock icon and trigger Wake & Connect directly from the Dock menu.
12. Duplicate a computer with **File ▸ Duplicate Computer…** (`Cmd+D`) and reorder computers in the list with **File ▸ Move Up** / **Move Down** or drag-and-drop.
13. Pick Tailscale peers with **Choose from Tailscale…** in the editor, or import existing Sunshine setups with **File ▸ Import from Moonlight…**.
14. Check all computers at once with **Run ▸ Check All Computers** (`Cmd+Shift+K`).
15. Mark a computer with **File ▸ Connect on Launch**. Quit and reopen WakeDeck. Cancel the countdown once and check that the timeline records the cancellation before any check or wake. Reopen while holding Option and verify the countdown is skipped. Then reopen without Option and let the countdown start Wake & Connect.
16. Copy a **Check** link from **File ▸ Copy Link**, paste it into a Shortcut's **Open URLs** action and quit WakeDeck. Run the Shortcut and verify that it opens WakeDeck and checks the linked computer without starting Connect on Launch.
17. Edit a Moonlight computer with a saved app. Set **Connect** to **Start streaming an app**, click **Choose from Moonlight…**, select an app and check that **App to stream** is filled with its exact name. Save and reopen the editor to check the selection was saved.
18. Set WakeDeck's wait limit longer than the Mac's idle-sleep interval and start Wake & Connect for a computer that will take longer than that interval to answer. Leave the Mac idle with its lid open. The display may turn off while WakeDeck keeps checking. Verify that the run can finish and ordinary idle sleep can resume afterward.

## Files

| File | Role |
|---|---|
| `src/core/MacAddress.h/.cpp` | Parses and formats a 48-bit hardware address. `parse` returns `std::optional`, so invalid text never produces a half-built object. |
| `src/core/MagicPacket.h/.cpp` | Builds the 102-byte frame from a `MacAddress`, plus a hex dump for diagnostics. |
| `src/core/WakePlan.h/.cpp` | `WakeTarget` (destination, ports, repeat, interval), `expandWakePlan`, which turns it into the ordered list of sends, and `parsePortList`. |
| `src/core/UdpSender.h/.cpp` | `resolveIPv4`, the `DatagramSink` interface, and `UdpSender`, the BSD-socket implementation. The only core file that talks to the operating system. |
| `src/core/WakeSender.h/.cpp` | `sendWake`: runs a plan through any `DatagramSink` and returns a `WakeReport` listing every attempt. Used by the synchronous `wake` command. |
| `src/engine/ProbeResult.h/.cpp` | `ProbeStatus` and `ProbeResult`: what one check observed, in words. |
| `src/engine/ServiceProbe.h/.cpp` | `Probe`, the asynchronous check interface; `TcpProbe` and `SunshineProbe`; `interpretServerInfo`, which reads Sunshine's XML; `makeProbe`. |
| `src/engine/QtWaker.h/.cpp` | `WakeConfig` with its destination mode and resend interval; the `Waker` interface and `QtWaker`: resolves the destination asynchronously, or asks an injectable provider for the local broadcast addresses, and sends one step of the plan per timer tick, reusing the core's packet and plan. |
| `src/engine/LocalNetworks.h/.cpp` | `chooseBroadcastAddresses`, the pure rules for "every local network" (IPv4, up, running, can broadcast, not loopback, not point-to-point, no duplicates), and `readLocalInterfaces`, which describes this Mac's interfaces from `QNetworkInterface`. |
| `src/engine/Explain.h/.cpp` | `Observations` and `explainTimeout`, the "What happened" text, with what Tailscale showed at the end; `formatDuration`; `looksLikeTailscale`. |
| `src/engine/Tailscale.h/.cpp` | `parseTailscaleStatus` and `findTailscalePeer`, the pure reading of `tailscale status --json` and the matching of the check host to a device; `describeTailscale`; `ProcessTailscaleReader`, which runs the tool through `QProcess` with a 3 second limit; the reader factory the session uses. |
| `src/engine/TimingHistory.h/.cpp` | `TimingHistory`: the history file beside the profiles store, written atomically, with the last 20 times per computer; the typical time (median of the last ten), the "Usually ready" text and the "Taking longer than usual" threshold. |
| `src/engine/Moonlight.h/.cpp` | `MoonlightHost` and `readMoonlightSettings`/`readMoonlightFile`: parses Moonlight's preferences (`QSettings` / plist / ini), extracting addresses, ports, MACs (6-byte binary or string), and streaming apps, and converting them to `Profile`. `moonlightAppChoices` selects visible apps for the matched computer or lists them with their computer names. |
| `src/engine/BatchChecker.h/.cpp` | `BatchChecker`: asynchronous batch probe runner that checks multiple profiles concurrently and emits individual item updates and a final summary without blocking the event loop. |
| `src/engine/Session.h/.cpp` | `Session`, the Wake & Connect state machine (Checking, Waking, Waiting, Launching, Done, Failed), its timeline events and outcomes, the resends while it waits, the Tailscale reads before the first check and at a timeout, the learned-timing lines and the time from the wake request to ready; the `Launcher` interface with `NoLauncher`, and the factory for the idle-sleep hold. |
| `src/engine/KeepAwake.h`, `src/mac/KeepAwake.mm` | The idle-sleep hold interface and its IOKit implementation. The assertion is released when the hold is destroyed. |
| `src/engine/Profile.h/.cpp` | `Profile` and `ClientConfig`, the saved-computer value types; `toJson` and `profileFromJson` with full validation; `suggestedDuplicateName` and `moveProfile`; `clientConfigError`, the one set of client rules; name helpers. |
| `src/engine/ProfileStore.h/.cpp` | Reads and writes the profiles file atomically, with the schema version, recovery of unreadable files and single-profile import and export. |
| `src/engine/AppLocator.h`, `src/mac/AppLocator.mm` | The platform interface and its macOS implementation in Objective-C++: Launch Services, `NSBundle`, `NSWorkspace`. The engine's only file that speaks to AppKit. |
| `src/engine/ClientLauncher.h/.cpp` | `resolveLaunch`, which turns a `ClientConfig` and a host into the exact program and arguments or an explanation of what was searched; `ClientLauncher`, the `Launcher` that runs it and reports the process it started. |
| `src/engine/ProcessWatcher.h/.cpp` | `ProcessWatcher`: reports on the event loop when one process exits, through a kqueue (`EVFILT_PROC`, `NOTE_EXIT`) whose descriptor a `QSocketNotifier` watches; a process already gone is reported too. Owns and closes the kqueue. |
| `src/engine/UrlCommand.h/.cpp`, `src/app/UrlCommand.h` | `parseUrlAction`, `urlActionName`, `parseWakeDeckUrl`, and `formatWakeDeckUrl` live in `wakedeck_engine` so the app and `wakedeck-cli profile link` share one URL parser and formatter; `src/app/UrlCommand.h` re-exports them into `wakedeck::app`. |
| `src/app/main.cpp` | Creates the application and the window, or runs `--diagnose` without a window. Handles `QEvent::FileOpen` for incoming `wakedeck://` URLs, gives a startup link priority and starts the Connect on Launch countdown when appropriate. |
| `src/app/MainWindow.h/.cpp` | The window: the list of computers, the details pane, the run controls, the two facts, the timeline and the "What happened" box; menus for import, export, the example, help and **Quit When Client Closes**, which it keeps in `QSettings` and carries out with a `ProcessWatcher`. Takes the factories for a run as a parameter, and the quit as a replaceable hook, so tests drive it with fakes. **Notify When Ready** and the wait progress, with the notifier, the Dock progress and the "is WakeDeck the active application" test replaceable in the same way. Owns the Connect on Launch mark and countdown, and puts links on the clipboard. |
| `src/app/SystemServices.h/.cpp`, `src/mac/SystemServices.mm` | The `Notifier` and `DockProgress` interfaces with do-nothing versions, and their macOS implementations in Objective-C++: `UNUserNotificationCenter`, used only by an application bundle with an identifier and only on Qt's `cocoa` platform, and an `NSDockTile` view that draws the application icon and the bar itself. The same drawing writes the `--diagnose` picture. |
| `src/app/WaitProgress.h/.cpp` | `waitProgress`, the one pure function behind the bar and the Dock: fraction and text from the time waited, the typical time and the limit. |
| `src/app/Diagnose.h/.cpp` | The `--diagnose` report, Tailscale's state and device count included. |
| `src/app/ProfileEditorDialog.h/.cpp` | The add/edit dialog with the Wake, Check and Connect groups, their Test buttons and the same validation as the file format. The stream app picker uses an injectable Moonlight reader. |
| `src/cli/main.cpp` | Command dispatch and the synchronous `wake` command. |
| `src/cli/Flags.h/.cpp` | The small option parser shared by every command: values, switches, positional words, help anywhere. |
| `src/cli/SessionFlags.h/.cpp` | Turns flags into `SessionConfig` and `ClientConfig`, so `connect`, `launch` and `profile add` accept the same options. |
| `src/cli/ConnectCommand.h/.cpp`, `src/cli/LaunchCommand.h/.cpp`, `src/cli/ProfileCommand.h/.cpp` | The `check`, `connect`, `launch` and `profile` commands. `connect` supplies the idle-sleep hold factory for a full run. |
| `examples/example-profile.json` | A complete fictional profile; bundled into the app for **Load Example**, and importable from the command line. |
| `tests/check.h`, `tests/test_core.cpp`, `tests/test_loopback.cpp` | Framework-free unit tests of the core and the loopback socket test (Milestone 1). |
| `tests/test_engine.cpp`, `tests/test_profiles.cpp`, `tests/test_launcher.cpp` | Qt Test suites for the engine, the profiles and the launcher. |
| `tests/fake_agent.mm`, `tests/agent_bundle.h` | A windowless AppKit process, and the helper that wraps it in a background-only bundle, so `test_launcher` and `test_gui` can try the open path and the process watcher without any visible application. |
| `tests/temp_app.h` | Owns a temporary test bundle's registration and unregisters it before the directory is removed. Checks whether the test temporary folder is inside the home folder. |
| `tests/test_gui.cpp` | Qt Test suite for the window and the editor on the offscreen platform, with fake probes, wakers and launchers and temporary profiles and settings. |
| `tests/cli_test.sh` | Runs the built tool through usage errors, `--dry-run`, the `profile` command on a temporary store, `launch` with harmless clients, and `check`/`connect` on loopback ports. |
| `packaging/Info.plist.in` | The app's Info.plist: identifier, version, icon, minimum macOS, the local-network explanation. |
| `packaging/icon/` | `make-icon.swift` draws the icon with CoreGraphics; `make-icns.sh` turns it, or any 1024 × 1024 PNG, into `WakeDeck.icns`, which is committed. |
| `packaging/licenses/` | The GNU LGPL v3 and GPL v3 texts and the third-party notice for Qt, copied into the app bundle. |
| `packaging/get-qt.sh` | Downloads Qt's official macOS binaries for release builds with aqtinstall, no Qt account needed. |
| `packaging/make-release.sh` | Builds, tests, bundles, signs, notarizes and staples the app, and produces the disk image with its checksum. |
| `CMakeLists.txt`, `Makefile` | CMake defines the libraries, the app bundle, the tool and the tests; the Makefile is the entry point and drives CMake. |

## Architecture

The core has no Qt and no event loop; it is plain C++17 that any program could link. The engine depends on the core and on Qt Core and Qt Network, plus one Objective-C++ file for the macOS application services. `Session` never names a concrete probe, waker or launcher: it receives factories that create them, so the tests hand it scripted fakes while the app and the tool hand it the real ones. `Profile` is a value type that converts to the `SessionConfig` the session runs and the `ClientConfig` the launcher resolves; `ProfileStore` is the only code that reads or writes the profiles file. The window is a thin layer: it starts sessions, probes, wakers and launchers and displays what they report, and it receives the factories for a run from outside, which is how the GUI tests run it without a network. Every asynchronous object emits one `finished` signal and is deleted with `deleteLater`, never from inside the signal handler.

## Techniques used

- Byte-level data with the C++17 standard library: `std::array<std::uint8_t, N>`, `std::optional` for parse results, `std::string_view` parsing, `std::from_chars`.
- Resource management with RAII: a socket descriptor and a kqueue descriptor, each owned by one object, released in its destructor, non-copyable.
- Interfaces separating policy from mechanism: `DatagramSink`, `Probe`, `Waker`, `Launcher`, with factories so tests substitute fakes, in the engine and in the window alike.
- Event-driven programming without threads: Qt signals and slots, timers, asynchronous sockets and name lookups, a kernel event queue (kqueue) for another process's exit; a state machine (`Session`) that advances only when something finishes; a window that never blocks.
- A serialization boundary: value types in memory, JSON on disk, validation at the edge with messages that name the field, a schema version for the future, atomic writes and recovery that never deletes the user's data.
- A platform layer: a plain C++ interface implemented once in Objective-C++, so AppKit, blocks and automatic reference counting stay in one file, and a system completion handler that hops back onto the Qt event loop before touching any object.
- A graphical interface kept thin: Qt Widgets, layouts and dialogs that only display what the engine reports, testable on the offscreen platform without a screen.
- BSD sockets and HTTP by hand on the test side: `getaddrinfo`, `socket`, `setsockopt(SO_BROADCAST)`, `sendto`, `bind`, `recvfrom`, a fake HTTP server built on `QTcpServer`.
- Build systems: a Makefile with pattern rules in Milestone 1, then CMake targets, static libraries, Qt's automatic moc, a second language in one target, a macOS application bundle and embedded resources, with the Makefile kept as the entry point.
- Shipping software on macOS: deployment targets and how to verify them in the binaries (`vtool`), bundling frameworks with `macdeployqt`, code signing from the inside out, the hardened runtime, notarization and stapling, and Gatekeeper's assessment.
