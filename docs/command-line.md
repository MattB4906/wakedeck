# Command-line reference

`wakedeck-cli` is inside the app and shares its saved computers:

```bash
/Applications/WakeDeck.app/Contents/MacOS/wakedeck-cli --help
```

In a development build it is `build/wakedeck-cli`.

## Commands

```
wakedeck-cli wake    --mac <address> --to <host>|--local-networks [--ports 9,7] [--repeat 5] [--interval-ms 100] [--dry-run]
wakedeck-cli check   --host <host> [--port 47989] [--kind sunshine|tcp] [--timeout-ms 2000]
wakedeck-cli check   --profile <name> [--store <file>] [--timeout-ms <ms>]
wakedeck-cli check   --all [--store <file>] [--timeout-ms <ms>]
wakedeck-cli connect --check-host <host> [--check-port 47989] [--check sunshine|tcp] [--probe-timeout-ms 2000]
                     [--poll-s 3] [--timeout-s 120] [--mac <address> --to <host>|--local-networks [--ports 9,7] [--repeat 5]
                     [--interval-ms 100] [--resend-s 15]]
                     [--client none|moonlight|custom] [--client-path <path>] [--launch open|stream] [--app <name>] [--client-args "<arguments>"]
wakedeck-cli connect --profile <name> [--poll-s 3] [--timeout-s 120]
wakedeck-cli launch  --profile <name> [--dry-run]
wakedeck-cli launch  --host <host> --client moonlight|custom [--client-path <path>] [--launch open|stream] [--app <name>]
                     [--client-args "<arguments>"] [--dry-run]
wakedeck-cli profile list | show <name> | remove <name> | import <file.json> [--replace] | export <name> <file.json>
wakedeck-cli profile duplicate <name> [<new-name>] [--replace] [--store <file>]
wakedeck-cli profile move <name> --to <top|bottom|1..N> [--store <file>]
wakedeck-cli profile import-moonlight [--from <file>] [--replace] [--dry-run] [--store <file>]
wakedeck-cli profile link <name> [--action connect|check|wake|open] [--store <file>]
wakedeck-cli profile add --name <name> --check-host <host> [check, wake and client options as for connect] [--notes <text>] [--replace]
wakedeck-cli <command> --help
```

## Options

`--local-networks` replaces `--to` (exactly one of the two goes with `--mac`): the wake request goes to the broadcast address of every local network of this Mac, read again for every send. `wake --dry-run --local-networks` lists those addresses and says that no packet was sent; reading the interface list is not network traffic. `--resend-s` sets how often `connect` sends the wake request again while it waits, 0 for once or 5 to 600 seconds, default 15; `profile add` saves it.

Every `profile` form, `connect --profile`, `launch --profile`, and `check --profile`/`--all` accept `--store <file>` to use another profiles file; the default is the same file the app uses, `~/Library/Application Support/WakeDeck/profiles.json`, so computers added in the app are available to the tool and vice versa. Profile names are matched without regard to case.

`connect --profile` reads the learned timing from the history file beside the store and records there a run whose service answered after a wake request, also when the client then failed; `profile remove` removes the computer's times too. Ad-hoc `connect` records nothing. For a Tailscale host, `connect` and `check` run Tailscale's own `status --json` on this Mac, as the app does.

## Exit codes

| Command | Codes |
|---|---|
| `wake` | 0 all packets sent; 1 usage error; 2 destination not resolved or no local network found; 3 socket error or some packets not sent |
| `check` | 0 ready (or all ready with `--all`); 1 usage error; 2 not ready (or some not ready with `--all`) |
| `connect` | 0 ready, and the client launched if one is configured; 1 usage error; 2 timed out or profile not found; 3 wake request failed; 4 client not found or not launched; 6 Tailscale is not connected on this Mac (Tailscale hosts only; nothing was checked or sent) |
| `launch` | 0 launched or would be; 1 usage error; 2 client not found or not started |
| `profile` | 0 done; 1 usage error; 2 not found, already exists, Moonlight file missing or empty, or a file problem |
