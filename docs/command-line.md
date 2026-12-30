# WakeDeck 2.0 command-line reference

The signed app includes `wakedeck-cli`. Set `wd` once in your Terminal session to use the examples below.

```bash
wd=/Applications/WakeDeck.app/Contents/MacOS/wakedeck-cli
"$wd" --version
"$wd" --help
"$wd" connect --help
"$wd" profile list
```

For a development build, use `wd=build/wakedeck-cli` from the repository root. Ask any command for `--help`.

The app and CLI share `~/Library/Application Support/WakeDeck/profiles.json`. Names are case-insensitive. Quote names containing spaces. Use `--store <file>` with any `profile` command, any `--profile` invocation or `check --all` to select another store. Changes to the default store appear in the app when it can safely reload.

## Choose a command

| Goal | Example | What happens |
|---|---|---|
| See the saved settings | `"$wd" profile show "Gaming PC"` | Prints one profile as JSON. |
| Check a service once | `"$wd" check --profile "Gaming PC"` | Reports the answer without waking the PC. |
| Inspect the wake routes | `"$wd" wake --profile "Gaming PC" --dry-run` | Shows the routes without sending packets or starting a program. |
| Send a wake request | `"$wd" wake --profile "Gaming PC"` | Sends once using the configured routes. It cannot confirm the PC is awake. |
| Start a session | `"$wd" connect --profile "Gaming PC"` | Checks first, wakes if needed, waits for the service and opens the configured client. |
| Inspect the launch | `"$wd" launch --profile "Gaming PC" --dry-run` | Resolves the local client and shows what would run. |
| Review the setup before a trip | `"$wd" ready --profile "Gaming PC"` | Checks the setup without sending a wake request. |

## Check, connect and launch

```text
wakedeck-cli check --host <host> [--port 47989] [--kind sunshine|tcp] [--timeout-ms 2000]
wakedeck-cli check --profile <name> [--store <file>] [--timeout-ms <ms>]
wakedeck-cli check --all [--store <file>] [--timeout-ms <ms>]

wakedeck-cli connect --profile <name> [--store <file>] [--poll-s <s>] [--timeout-s <s>]
                     [--app <name>] [--quality <name>]
wakedeck-cli connect --check-host <host> [--check-port 47989] [--check sunshine|tcp]
                     [--probe-timeout-ms 2000] [--poll-s 3] [--timeout-s 120]
                     [wake options] [client options]

wakedeck-cli launch --profile <name> [--store <file>] [--app <name>] [--quality <name>] [--dry-run]
wakedeck-cli launch --host <host> --client moonlight|custom [client options] [--dry-run]
```

**Check** uses Sunshine's HTTP `GET /serverinfo` by default. Choose `tcp` to test a plain TCP connection. The default port is 47989 for both kinds, so specify your service's port when needed. A single check can take 100–60000 ms. `--all` checks saved computers in parallel, prints each result and finishes with a summary.

**Connect** waits even when there is no wake route and stops at readiness if there is no client. `--probe-timeout-ms` limits each probe. `--poll-s` sets the usual gap between probes (1–600 seconds). `--timeout-s` sets the wait limit (1–3600 seconds). Saved profiles use their own values unless overridden. Near the usual wake time, WakeDeck checks every second. The Mac can turn off its display while the command keeps it awake.

For hosts in `100.64.0.0/10` or ending in `.ts.net`, `connect` first asks Tailscale for its status. A disconnected status stops the run before waking. While waiting, WakeDeck looks for changes every five seconds. If the PC appears online but the service stays silent, a Tailscale ping can distinguish a responding PC from an unavailable service. When available, direct or relay information appears alongside the launch. The command waits up to three more seconds for that line. A failed single `check` can also show Tailscale's status.

**Launch** opens the client without checking or waking the PC. Both `launch` and `connect` return after the launch attempt. Use the app to watch for Moonlight closing and check whether the PC went to sleep.

## Wake routes

```text
wakedeck-cli wake --profile <name> [--store <file>] [--dry-run]
wakedeck-cli wake --mac <address> (--to <host> | --local-networks)
                  [--ports 9,7] [--repeat 5] [--interval-ms 100] [backup] [--home-device <name>] [--dry-run]
wakedeck-cli wake --wake-command <absolute-path> [--wake-args <arguments>] [--wake-timeout-s 20]
                  [--mac <address>] [backup] [--home-device <name>] [--dry-run]
```

Use the same route options with `connect --check-host` and `profile add`. A saved profile supplies its own routes.

- **Magic packet.** Give the PC's hardware address and either a destination or `--local-networks`. The latter reads the IPv4 broadcast addresses of active local networks for each send and skips tunnels. Ports are used in list order. `--repeat` is the number of packets per port (1–100). The gap between packets is 0–10000 ms.
- **Command.** Supply the full path of a program that can wake the PC without a terminal, such as a script on this Mac that contacts a device at home. A zero exit status means the program reported success. The time limit is 1–120 seconds. On timeout or interruption WakeDeck stops the command's process group.
- **Backup.** Choose either `--backup-to <host>` or `--backup-local-networks` for another packet route. Set `--backup-ports` if needed. The backup uses the main MAC unless you give `--backup-mac`. For a backup program, use `--backup-command <absolute-path>`, optionally with `--backup-args` and `--backup-timeout-s`. Both routes start together.
- **Home device.** `--home-device <name>` identifies the Tailscale device forwarding to your home network. It helps explain an expired login or offline device. The destination still comes from the route. `connect` can also identify a forwarding device from its advertised network and warn about overlapping home and local addresses.

Preview a packet using an example MAC and broadcast address.

```bash
"$wd" wake --mac 00:00:5E:00:53:2A --to 192.168.1.255 --ports 9,7 --dry-run
```

Only `connect` and `profile add` take `--resend-s`. Use 0 for one attempt or 5–600 seconds for repeats. Packet routes default to 15 seconds and command routes to 0. A backup command runs only once and can keep running while the primary repeats. Backup packets accompany repeats.

`wake` reports a partial send as exit 3. `connect` can continue when one route worked, even if the backup is still running. When a wake command runs, the service gets its full wait time after the first success or the command finishes. A command that started and then failed may have sent a packet. In that case WakeDeck checks for an answer without counting the failure as a successful send.

## Clients, apps and quality

For a new profile or a command without `--profile`, select `--client none` (the default for `connect`), `moonlight` or `custom`.

- Moonlight defaults to `--launch open`. Use `--launch stream --app Desktop` to start streaming. An optional `--client-path` overrides automatic discovery.
- A custom client requires `--client-path <absolute-path>`. In `--client-args`, `{host}` becomes the check address. Wake and client arguments are split without a shell. Quote the whole string for your terminal and quote individual arguments with spaces inside it, for example `--client-args '"Living Room" {host}'`.
- `--ssh-user <name>` saves the user name for the app's Terminal shortcut. Saving it does not initiate a connection or run a command on the PC.

This example **saves a profile**. Replace the example addresses and names first.

```bash
"$wd" profile add --name "Gaming PC" --check-host pc.example.net \
  --mac 00:00:5E:00:53:2A --to 192.168.1.255 --ports 9,7 \
  --client moonlight --launch stream --app Desktop \
  --qualities 'Home=2560x1440,120fps,80000kbps,hdr=on;Away=1920x1080,60fps,codec=HEVC' \
  --quality Home
```

Use up to 12 uniquely named presets in Moonlight stream mode. Separate presets with a semicolon and settings with commas. Resolution ranges from 640×360 to 7680×4320, frame rate from 10 to 480 fps, and bitrate from 500 to 500000 kbps. HDR accepts `default`, `on` or `off`. Codec accepts `default`, `auto`, `H.264`, `HEVC` or `AV1`. Omit settings to leave them to Moonlight. With resolution and frame rate set together, WakeDeck calculates a bitrate unless you supply one. If only one of those two is set, Moonlight calculates it using its saved setting for the other.

For one run, use `--app` or `--quality` with `connect --profile` or `launch --profile`. The app must be the saved choice or an app Moonlight knows for the PC. The quality must belong to that profile. Neither choice changes the saved profile. If another app is open, the CLI reports it and proceeds with the requested app. Moonlight handles any confirmation before closing the other app.

## Ready to leave

```text
wakedeck-cli ready --profile <name> [--store <file>] [--wake-test]
```

`ready` reports `OK`, `CHECK` or `UNKNOWN` for each relevant item. It checks Tailscale, login expiry, home routing and address overlap, Moonlight pairing, the service and the last successful wake. It flags logins expiring in under 45 days and a last successful wake more than 30 days ago. A single wake route is enough. An unknown result alone does not set exit code 2.

**`--wake-test` can wake the PC for real.** Put the PC to sleep first. The test stops if the PC appears to be on. Otherwise it uses the saved routes, times the response and checks again three minutes later. It records the result without opening Moonlight. A successful test replaces the previous wake verdict, but other outstanding `CHECK` items still give exit code 2.

## Manage profiles and links

Every form below also accepts `--store <file>`.

```text
wakedeck-cli profile list
wakedeck-cli profile show <name>
wakedeck-cli profile add --name <name> --check-host <host> [connect options] [--notes <text>] [--replace]
wakedeck-cli profile duplicate <name> [<new-name>] [--replace]
wakedeck-cli profile move <name> --to <top|bottom|1..N>
wakedeck-cli profile remove <name>
wakedeck-cli profile import <file.json> [--replace]
wakedeck-cli profile import-moonlight [--from <file>] [--replace] [--dry-run]
wakedeck-cli profile export <name> <file.json>
wakedeck-cli profile approve <name>
wakedeck-cli profile link <name> [--action connect|check|wake|open] [--app <name>] [--quality <name>]
```

`profile add` takes the check, wake and client options from the direct form of `connect`. Use `--replace` deliberately to overwrite an existing computer. `profile import-moonlight --dry-run` previews Moonlight's saved computers. A profile export contains addresses, paths and arguments. Review it before sharing.

`profile link` prints a `wakedeck://` URL for the app. It defaults to `connect`. Only `connect` and `open` support app and quality choices. A link identifies the computer by name. It carries neither a store path nor a program approval.

**Review programs before approval.** Run `profile show` and read every command, client path and argument. `profile approve` immediately approves all listed programs for that profile without another prompt. Approvals are shared by matching program and argument combinations in the same store. Importing grants no new approvals. Programs typed directly into a command or saved via `profile add` are already authorized. Existing version 1 and 2 stores keep their prior programs on upgrade. The usual Moonlight installation needs no approval.

The first save over an older default store keeps `profiles.v1-backup.json` or `profiles.v2-backup.json`. Saved-profile connections record up to 20 wake times per PC in `history.json` and the latest 50 runs across computers in `runs.json`. A measured wake still counts if the client fails to open. `profile remove` also removes the computer's timings and runs. Direct `connect --check-host` runs do not create these records.

## Exit codes

All commands use 1 for invalid usage. Commands that need a saved profile use 2 if it cannot be loaded. A refused program returns 7 before the affected action starts. Dry runs start no programs and require no approval.

| Command | 0 | Other results |
|---|---|---|
| `wake` | All sends succeeded or the preview completed | 2 for an unresolved simple packet destination, no local broadcast network or waking disabled. 3 for partial or failed sends, including resolution failures with a profile, command, backup or home device. |
| `check` | Ready, or all saved computers ready | 2 for any unready computer or an empty `--all` list. |
| `connect` | Ready and any configured client started | 2 for timeout, 3 for wake failure, 4 for launch failure, 6 for Tailscale disconnected on this Mac when checking a Tailscale host. |
| `launch` | Started or resolved for preview | 2 if the client cannot be found or started. |
| `ready` | No `CHECK` items and any requested wake test worked | 2 if attention is needed or the wake test did not succeed. |
| `profile` | Operation completed | 2 for a collision, invalid link choice, missing Moonlight data or a file problem. |

An interrupted `connect`, `ready` or route-based `wake` returns 130 for SIGINT or 143 for SIGTERM.
