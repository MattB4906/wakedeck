# WakeDeck

[![Build and test](https://github.com/MattB4906/wakedeck/actions/workflows/build.yml/badge.svg)](https://github.com/MattB4906/wakedeck/actions/workflows/build.yml)
[![Latest release](https://img.shields.io/github/v/release/MattB4906/wakedeck?label=release)](https://github.com/MattB4906/wakedeck/releases/latest)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue)](LICENSE)

**Wake a sleeping computer, wait until it is really ready, then open your client.**

WakeDeck is a macOS app and command-line tool, written in C++17 with Qt 6. It sends a Wake-on-LAN packet, checks that the service you need has answered, and opens the app you connect with, for example Moonlight for a PC that runs Sunshine.

Waking a PC remotely usually means a script that prints "sent" and leaves you guessing. WakeDeck keeps two facts apart: the **wake request was sent**, and the **service is ready**.

## Features

- **Wake & Connect in one click**, from the window, the Dock menu, a `wakedeck://` link or Terminal
- **Real readiness checks** for Sunshine or any TCP port, with a timeline of what happened and why
- **Repeated wake requests** while waiting, to one address or to every local network your Mac is on
- **Connect on Launch**, notifications, Dock progress and an estimate learned from earlier wakes
- **Tailscale and Moonlight support**: pick a Tailscale device, or import your Moonlight computers
- **Check All Computers** to see at a glance which ones are ready

## Install

You need a Mac with Apple Silicon and macOS 13 Ventura or later.

1. Download `WakeDeck-<version>.dmg` from the [latest release](https://github.com/MattB4906/wakedeck/releases/latest) and open it.
2. Drag **WakeDeck** onto **Applications** and open it. The app is signed with a Developer ID and notarized by Apple.
3. Click **Add…** and describe your computer, or choose **File ▸ Load Example** to look around first.

macOS may ask whether WakeDeck may find devices on your local network. Allow it, or it cannot wake or check computers there.

To remove WakeDeck, move it to the Bin and delete `~/Library/Application Support/WakeDeck`, where your computers and their wake times are kept.

## Command line

The tool inside the app uses the same saved computers:

```bash
/Applications/WakeDeck.app/Contents/MacOS/wakedeck-cli connect --profile "Living Room PC"
```

## Build from source

```bash
brew install cmake ninja qt
git clone https://github.com/MattB4906/wakedeck.git
cd wakedeck
make            # build the app, the tool and the tests
make test       # run every test
make run-app    # open the app
```

You need the Xcode Command Line Tools, CMake 3.21 or later and Qt 6.7 or later.

## Documentation

- [User guide](docs/user-guide.md): how waking works, setting up a computer, saved profiles and limits
- [Command-line reference](docs/command-line.md): every command, option and exit code
- [Development](docs/development.md): architecture, tests and making a release
- [Changelog](CHANGELOG.md): what changed in each version

## License

[MIT](LICENSE). WakeDeck uses the Qt framework 6.11.3 under the GNU LGPL v3, linked dynamically and unmodified. The licence texts are in [packaging/licenses](packaging/licenses) and inside the app. Qt's source code is at `download.qt.io/official_releases/qt/6.11/6.11.3/single/`, and the [notice](packaging/licenses/THIRD-PARTY-NOTICES.txt) explains how to replace Qt's libraries in the app with your own build.
