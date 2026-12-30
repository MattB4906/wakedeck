# WakeDeck

[![Build and test](https://github.com/MattB4906/wakedeck/actions/workflows/build.yml/badge.svg)](https://github.com/MattB4906/wakedeck/actions/workflows/build.yml)
[![Latest release](https://img.shields.io/github/v/release/MattB4906/wakedeck?label=release)](https://github.com/MattB4906/wakedeck/releases/latest)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue)](LICENSE)

**Wake your gaming PC from your Mac and start a Moonlight stream.**

Click **Connect**. WakeDeck checks Sunshine first. If your PC needs waking, WakeDeck sends a wake request, shows how long your PC usually takes and opens Moonlight as soon as Sunshine answers.

<img src="docs/connecting.png" alt="WakeDeck waiting for Sunshine on a sample PC after sending a wake request over Tailscale" width="740">

## What you can do

- **Set up a PC** from Moonlight, Tailscale or an address. Choose Desktop or another app to stream.
- **Wake from away** through a device on your home network or a command you trust. Add a second wake method if you need one.
- **Test before travelling.** Ready to Leave checks your setup. A guided wake test checks again three minutes after the PC answers.
- **Choose an app and quality for one session.** See when another app is already open on the PC.
- **Check after playing.** Put your PC to sleep inside the stream. WakeDeck can check whether it stopped answering before quitting.
- **Automate connections** with Connect on Launch, the Dock menu, Shortcuts links or the command-line tool. You can also check a TCP port and launch a different client.

## Install

You need a Mac with Apple Silicon and macOS 13 Ventura or later.

1. Download `WakeDeck-<version>.dmg` from the [latest release](https://github.com/MattB4906/wakedeck/releases/latest) and open it.
2. Drag **WakeDeck** onto **Applications** and open it. The app is signed with a Developer ID and notarized by Apple.
3. Pair Moonlight with Sunshine, then choose **File ▸ Set Up a Computer…**. To explore with a sample PC, choose **File ▸ Load Example**.

**Upgrading from 1.x?** Your computers, wake history and preferences carry over. The first save backs up the old profile format. See [upgrading and going back](docs/user-guide.md#upgrading-and-going-back) before switching versions.

macOS may ask whether WakeDeck may find devices on your local network. Allow it, or it cannot wake or check computers there.

To remove WakeDeck, move it to the Bin and delete `~/Library/Application Support/WakeDeck`, where your computers and their wake times are kept.

## Command line

The tool inside the app uses the same saved computers. Check your setup before connecting.

```bash
/Applications/WakeDeck.app/Contents/MacOS/wakedeck-cli ready --profile "Living Room PC"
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
