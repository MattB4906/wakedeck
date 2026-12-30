#!/bin/sh
# Exercises wakedeck-cli's argument handling, exit codes and dry-run output.
# Only --dry-run and invalid inputs are used, so nothing is resolved or sent.
# Exit codes 2 (unresolved destination) and 3 (socket failure) need a real
# network and are not covered here.
#
# Usage: sh tests/cli_test.sh path/to/wakedeck-cli
set -u
CLI=${1:?usage: cli_test.sh <path to wakedeck-cli>}
# Never run the real Tailscale tool: a missing path switches it off; the
# Tailscale cases below point it at a fake script instead.
WAKEDECK_TAILSCALE_CLI=/nonexistent/wakedeck-test-tailscale
export WAKEDECK_TAILSCALE_CLI
WAKEDECK_MOONLIGHT_PLIST=/nonexistent/wakedeck-test-moonlight.plist
export WAKEDECK_MOONLIGHT_PLIST
MAC=00:00:5E:00:53:2A
TO=192.168.1.255
total=0
failed=0

# expect <exit code> <description> -- <arguments...>
expect() {
    want=$1
    what=$2
    shift 3
    out=$("$CLI" "$@" 2>&1)
    got=$?
    total=$((total + 1))
    if [ "$got" -ne "$want" ]; then
        failed=$((failed + 1))
        echo "FAILED: $what: exit code $got, expected $want"
        echo "$out" | head -3
    fi
}

# contains <description> <text that must appear> -- <arguments...>
contains() {
    what=$1
    needle=$2
    shift 3
    out=$("$CLI" "$@" 2>&1)
    total=$((total + 1))
    case "$out" in
        *"$needle"*) ;;
        *) failed=$((failed + 1)); echo "FAILED: $what: output does not contain '$needle'" ;;
    esac
}

expect 0 "--help" -- --help
expect 0 "-h" -- -h
expect 0 "--version" -- --version
expect 0 "wake --help" -- wake --help
expect 0 "dry run" -- wake --mac "$MAC" --to "$TO" --dry-run

expect 1 "no arguments" --
expect 1 "unknown command" -- sleep
expect 1 "missing --mac" -- wake --to "$TO" --dry-run
expect 1 "missing --to" -- wake --mac "$MAC" --dry-run
expect 1 "--mac without a value" -- wake --to "$TO" --mac
expect 1 "invalid MAC" -- wake --mac nope --to "$TO" --dry-run
expect 1 "invalid port list" -- wake --mac "$MAC" --to "$TO" --ports 9,0 --dry-run
expect 1 "repeat 0" -- wake --mac "$MAC" --to "$TO" --repeat 0 --dry-run
expect 1 "repeat 101" -- wake --mac "$MAC" --to "$TO" --repeat 101 --dry-run
expect 1 "interval 10001" -- wake --mac "$MAC" --to "$TO" --interval-ms 10001 --dry-run
expect 1 "unknown option" -- wake --mac "$MAC" --to "$TO" --bogus --dry-run

expect 0 "check --help" -- check --help
expect 0 "connect --help" -- connect --help
expect 1 "check without host" -- check
expect 1 "check with bad port" -- check --host 192.0.2.10 --port 0
expect 1 "check with bad kind" -- check --host 192.0.2.10 --kind bogus
expect 1 "check with unknown option" -- check --host 192.0.2.10 --bogus
expect 1 "check with --host and --profile" -- check --host 192.0.2.10 --profile "Test PC"
expect 1 "check with --profile and --all" -- check --profile "Test PC" --all
expect 1 "check with --host and --all" -- check --host 192.0.2.10 --all
expect 1 "check with --profile and --port" -- check --profile "Test PC" --port 47989
expect 1 "check with --all and --port" -- check --all --port 47989
expect 1 "check with --profile and --kind" -- check --profile "Test PC" --kind tcp
expect 1 "check with --host and --store" -- check --host 192.0.2.10 --store /nonexistent/profiles.json
expect 1 "check with bad timeout-ms" -- check --profile "Test PC" --timeout-ms 500ms
expect 1 "connect without check host" -- connect
expect 1 "connect with --mac but no --to" -- connect --check-host 192.0.2.10 --mac "$MAC"
expect 1 "connect with --ports but no wake" -- connect --check-host 192.0.2.10 --ports 9
expect 1 "connect with bad check kind" -- connect --check-host 192.0.2.10 --check bogus
expect 1 "connect with bad timeout" -- connect --check-host 192.0.2.10 --timeout-s 0

# Every local network (1.2). The dry run only reads this Mac's interface list;
# its addresses are checked for shape here and never stored or printed.
expect 0 "wake dry run on every local network" -- wake --mac "$MAC" --local-networks --dry-run
contains "local dry run says nothing was sent" "no packet was sent" -- wake --mac "$MAC" --local-networks --dry-run
contains "local dry run names the destination" "every local network of this Mac" -- wake --mac "$MAC" --local-networks --dry-run
total=$((total + 1))
if "$CLI" wake --mac "$MAC" --local-networks --dry-run 2>&1 | grep '^Network ' | grep -v ' none: ' | \
        grep -qvE '^Network +[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,3}$'; then
    failed=$((failed + 1)); echo "FAILED: local dry run lists something other than IPv4 addresses"
fi
expect 1 "wake with --to and --local-networks" -- wake --mac "$MAC" --to "$TO" --local-networks --dry-run
contains "wake with both names the conflict" "either --to or --local-networks" -- wake --mac "$MAC" --to "$TO" --local-networks --dry-run
contains "wake without a destination names both" "--to or --local-networks is required" -- wake --mac "$MAC" --dry-run
expect 1 "connect with --to and --local-networks" -- connect --check-host 192.0.2.10 --mac "$MAC" --to "$TO" --local-networks
expect 1 "connect with --local-networks but no --mac" -- connect --check-host 192.0.2.10 --local-networks

# Resending (1.2): 0 or 5 to 600 seconds, and only with a wake.
expect 1 "connect with --resend-s 3" -- connect --check-host 192.0.2.10 --mac "$MAC" --to "$TO" --resend-s 3
expect 1 "connect with --resend-s 601" -- connect --check-host 192.0.2.10 --mac "$MAC" --to "$TO" --resend-s 601
expect 1 "connect with --resend-s text" -- connect --check-host 192.0.2.10 --mac "$MAC" --to "$TO" --resend-s often
expect 1 "connect with --resend-s but no wake" -- connect --check-host 192.0.2.10 --resend-s 15
contains "resend error names the range" "--resend-s must be 0 (send once) or a whole number of seconds from 5 to 600" -- \
    connect --check-host 192.0.2.10 --mac "$MAC" --to "$TO" --resend-s 4
contains "connect help names --resend-s" "--resend-s" -- connect --help
contains "connect help names --local-networks" "--local-networks" -- connect --help
contains "profile help names --resend-s" "--resend-s" -- profile --help
contains "profile help names duplicate" "duplicate" -- profile --help
contains "profile help names move" "move" -- profile --help
contains "profile help names import-moonlight" "import-moonlight" -- profile --help
contains "profile help names link" "link" -- profile --help
contains "check help names --profile" "--profile" -- check --help
contains "check help names --all" "--all" -- check --help

contains "version string" "wakedeck-cli 2.0.0" -- --version
contains "help lists check" "check" -- --help
contains "help lists connect" "connect" -- --help
contains "help lists profile" "profile" -- --help
contains "general help names link" "link" -- --help
contains "help lists launch" "launch" -- --help

# The launch command, with harmless clients only: /usr/bin/true and /bin/echo.
expect 0 "launch --help" -- launch --help
expect 1 "launch without host or profile" -- launch
expect 1 "launch without client" -- launch --host 127.0.0.1
expect 1 "launch custom without path" -- launch --host 127.0.0.1 --client custom
expect 1 "launch with --store but no --profile" -- launch --host 127.0.0.1 --client custom --client-path /usr/bin/true --store /tmp/x.json
expect 0 "launch dry run of a custom client" -- launch --host 127.0.0.1 --client custom --client-path /usr/bin/true --dry-run
contains "dry run shows the program" "Would run:  /usr/bin/true" -- launch --host 127.0.0.1 --client custom --client-path /usr/bin/true --dry-run
contains "dry run substitutes the host" "/bin/echo hello 127.0.0.1" -- \
    launch --host 127.0.0.1 --client custom --client-path /bin/echo --client-args "hello {host}" --dry-run
expect 0 "launch a custom client" -- launch --host 127.0.0.1 --client custom --client-path /usr/bin/true
contains "launch reports success" "Launched custom client true" -- launch --host 127.0.0.1 --client custom --client-path /usr/bin/true
expect 2 "launch a missing custom client" -- launch --host 127.0.0.1 --client custom --client-path /nonexistent/wakedeck-client
contains "missing client is named" "not found" -- launch --host 127.0.0.1 --client custom --client-path /nonexistent/wakedeck-client
expect 1 "launch rejects a relative client path" -- launch --host 127.0.0.1 --client custom --client-path ok.sh --dry-run
contains "relative path error says absolute" "absolute" -- launch --host 127.0.0.1 --client custom --client-path ok.sh --dry-run
contains "connect help names exit codes" "2 timed out" -- connect --help
contains "connect help names exit code 6" "6 Tailscale is not connected" -- connect --help
contains "help shows --local-networks for wake" "--to <host>|--local-networks" -- --help

# Tailscale (1.2): a fake tool that reports Tailscale as stopped. connect stops
# before any check or wake request, so nothing is sent to 100.64.0.10.
TSDIR=$(mktemp -d)
cat > "$TSDIR/tailscale" <<'TOOL'
#!/bin/sh
[ "$1 $2" = "status --json" ] || exit 9
echo '{"BackendState": "Stopped", "Peer": {}}'
TOOL
chmod +x "$TSDIR/tailscale"
total=$((total + 1))
if "$TSDIR/tailscale" status --json | grep -q '"Stopped"'; then
    WAKEDECK_TAILSCALE_CLI="$TSDIR/tailscale"
    expect 6 "connect exits 6 when Tailscale is off" -- \
        connect --check-host 100.64.0.10 --check tcp --check-port 9 --poll-s 1 --timeout-s 1 --mac "$MAC" --to 127.0.0.1
    contains "connect says Tailscale is off" \
        "Tailscale is not connected on this Mac (state: Stopped), so 100.64.0.10 cannot be reached" -- \
        connect --check-host 100.64.0.10 --check tcp --check-port 9 --poll-s 1 --timeout-s 1 --mac "$MAC" --to 127.0.0.1
    WAKEDECK_TAILSCALE_CLI=/nonexistent/wakedeck-test-tailscale
else
    failed=$((failed + 1)); echo "FAILED: the fake Tailscale tool does not run; Tailscale cases skipped"
fi
rm -rf "$TSDIR"

# Profiles live in a temporary store here; the real one is never touched.
STOREDIR=$(mktemp -d)
STORE="$STOREDIR/profiles.json"
EXAMPLES="$(dirname "$0")/../examples"
expect 0 "profile --help" -- profile --help
expect 1 "profile without subcommand" -- profile --store "$STORE"
expect 1 "profile unknown subcommand" -- profile frobnicate --store "$STORE"
expect 0 "profile list on a missing store" -- profile list --store "$STORE"
contains "empty list says so" "No profiles" -- profile list --store "$STORE"
expect 1 "profile add without name" -- profile add --store "$STORE" --check-host 127.0.0.1
expect 1 "profile add without check host" -- profile add --store "$STORE" --name "Test PC"
expect 1 "profile add with custom client but no path" -- profile add --store "$STORE" --name "Test PC" --check-host 127.0.0.1 --client custom
expect 1 "profile add with stream but no app" -- profile add --store "$STORE" --name "Test PC" --check-host 127.0.0.1 --client moonlight --launch stream
expect 0 "profile add" -- profile add --store "$STORE" --name "Test PC" --check-host 127.0.0.1 --check-port 1 --check tcp \
    --mac "$MAC" --to 127.0.0.1 --repeat 2 --interval-ms 0 --client moonlight --launch stream --app Desktop --notes "loopback test"
expect 2 "profile add twice without --replace" -- profile add --store "$STORE" --name "test pc" --check-host 127.0.0.1
expect 0 "profile add with --replace" -- profile add --store "$STORE" --name "Test PC" --check-host 127.0.0.1 --check-port 1 --check tcp \
    --mac "$MAC" --to 127.0.0.1 --repeat 2 --interval-ms 0 --replace
contains "profile list shows the profile" "Test PC" -- profile list --store "$STORE"
contains "profile list shows the wake" "4 packets to 127.0.0.1" -- profile list --store "$STORE"
contains "profile show prints JSON" "\"mac\": \"00:00:5E:00:53:2A\"" -- profile show "Test PC" --store "$STORE"
expect 2 "profile show unknown name" -- profile show "Nobody" --store "$STORE"
expect 1 "client path without a client" -- profile add --store "$STORE" --name "Odd" --check-host 127.0.0.1 --client-path /x
expect 0 "profile export" -- profile export "Test PC" "$STOREDIR/exported.json" --store "$STORE"
expect 2 "export over the store itself is refused" -- profile export "Test PC" "$STORE" --store "$STORE"
contains "store survives the refused export" "Test PC" -- profile list --store "$STORE"
expect 2 "a single-profile file is not a store" -- profile list --store "$STOREDIR/exported.json"
contains "single-profile file is left alone" "\"name\": \"Test PC\"" -- profile show "Test PC" --store "$STORE"
expect 2 "profile import of an existing name" -- profile import "$STOREDIR/exported.json" --store "$STORE"
expect 0 "profile import with --replace" -- profile import "$STOREDIR/exported.json" --replace --store "$STORE"
expect 0 "profile import of the example" -- profile import "$EXAMPLES/example-profile.json" --store "$STORE"
contains "example appears in the list" "Living Room PC (example)" -- profile list --store "$STORE"
expect 2 "connect with an unknown profile" -- connect --profile "Nobody" --store "$STORE"
expect 1 "connect with --profile and a check flag" -- connect --profile "Test PC" --store "$STORE" --check-host 127.0.0.1
expect 1 "connect with --store but no --profile" -- connect --check-host 127.0.0.1 --store "$STORE"
expect 2 "connect from the profile times out on loopback" -- connect --profile "Test PC" --store "$STORE" --poll-s 1 --timeout-s 1
contains "connect from the profile names it" "Profile: Test PC" -- connect --profile "test pc" --store "$STORE" --poll-s 1 --timeout-s 1
contains "connect from the profile sends the wake" "Wake request sent: 4 packets to 127.0.0.1" -- \
    connect --profile "Test PC" --store "$STORE" --poll-s 1 --timeout-s 1
# ready (2.0): it only looks. Nothing listens on the port, so the connection is
# refused: the wake test then ends before it sends anything.
expect 0 "ready --help" -- ready --help
expect 1 "ready without a profile" -- ready --store "$STORE"
expect 1 "ready with an unknown option" -- ready --profile "Test PC" --store "$STORE" --fix
expect 2 "ready with an unknown profile" -- ready --profile "Nobody" --store "$STORE"
expect 2 "ready with something to look at" -- ready --profile "test pc" --store "$STORE"
contains "ready names the profile" "Profile: Test PC" -- ready --profile "test pc" --store "$STORE"
contains "a backup is optional" "OK       Second way to wake it: One route is set up. A backup is optional." -- ready --profile "Test PC" --store "$STORE"
contains "ready sums up" "things need attention" -- ready --profile "Test PC" --store "$STORE"
contains "the wake test wants the PC asleep" "it must be asleep first" -- ready --profile "Test PC" --store "$STORE" --wake-test
expect 1 "launch with profile and client flag" -- launch --profile "Test PC" --store "$STORE" --client custom --client-path /usr/bin/true
expect 2 "launch with an unknown profile" -- launch --profile "Nobody" --store "$STORE" --dry-run
expect 1 "connect with --profile and a client flag" -- connect --profile "Test PC" --store "$STORE" --client moonlight
expect 1 "connect with --profile and --resend-s" -- connect --profile "Test PC" --store "$STORE" --resend-s 30
expect 1 "connect with --profile and --local-networks" -- connect --profile "Test PC" --store "$STORE" --local-networks
contains "profile list shows the default resend" "again every 15 s while waiting" -- profile list --store "$STORE"
expect 0 "profile add on every local network" -- profile add --store "$STORE" --name "Local PC" --check-host 127.0.0.1 \
    --mac "$MAC" --local-networks --resend-s 30
contains "profile show stores the mode" "\"destinationMode\": \"localNetworks\"" -- profile show "Local PC" --store "$STORE"
contains "profile show stores an empty destination" "\"destination\": \"\"" -- profile show "Local PC" --store "$STORE"
contains "profile show stores the resend" "\"resendSeconds\": 30" -- profile show "Local PC" --store "$STORE"
contains "profile show writes version 3" "\"schemaVersion\": 3" -- profile show "Local PC" --store "$STORE"
contains "profile list describes every network" "10 packets to every local network of this Mac (ports 9 x5, 7 x5), again every 30 s" -- \
    profile list --store "$STORE"
expect 0 "profile add with --resend-s 0" -- profile add --store "$STORE" --name "Once PC" --check-host 127.0.0.1 \
    --mac "$MAC" --to 127.0.0.1 --resend-s 0
contains "profile list says sent once" "4 packets" -- profile list --store "$STORE"
contains "profile list shows a single send" "sent once" -- profile list --store "$STORE"
expect 0 "profile remove the 1.2 entries" -- profile remove "Once PC" --store "$STORE"
expect 0 "profile remove the local entry" -- profile remove "Local PC" --store "$STORE"
expect 0 "profile add with a custom client" -- profile add --store "$STORE" --name "Echo PC" --check-host 127.0.0.1 \
    --client custom --client-path /bin/echo --client-args "hi {host}"
expect 0 "launch --profile dry run" -- launch --profile "Echo PC" --store "$STORE" --dry-run
contains "launch --profile dry run shows the command" "Would run:  /bin/echo hi 127.0.0.1" -- launch --profile "Echo PC" --store "$STORE" --dry-run
expect 0 "launch --profile runs the client" -- launch --profile "Echo PC" --store "$STORE"
contains "launch --profile reports success" "Launched custom client echo hi 127.0.0.1" -- launch --profile "Echo PC" --store "$STORE"
expect 0 "profile remove" -- profile remove "Living Room PC (example)" --store "$STORE"
expect 2 "profile remove twice" -- profile remove "Living Room PC (example)" --store "$STORE"
printf 'this is not json' > "$STORE"
expect 0 "corrupt store is recovered" -- profile list --store "$STORE"
printf 'this is not json' > "$STORE"
expect 0 "corrupt store recovered again within the same second" -- profile list --store "$STORE"
printf 'this is not json' > "$STORE"
contains "corrupt store warns" "It was moved" -- profile list --store "$STORE"
rm -rf "$STOREDIR"

# Duplicate and move (1.3)
F2DIR=$(mktemp -d)
F2STORE="$F2DIR/profiles.json"
expect 1 "profile duplicate without profile" -- profile duplicate --store "$F2STORE"
expect 2 "profile duplicate unknown profile" -- profile duplicate "Nope" --store "$F2STORE"
expect 1 "profile move without profile" -- profile move --store "$F2STORE"
expect 1 "profile move without --to" -- profile move "Test PC" --store "$F2STORE"
expect 1 "profile move bad --to" -- profile move "Test PC" --to bogus --store "$F2STORE"
expect 2 "profile move unknown profile" -- profile move "Nope" --to top --store "$F2STORE"

expect 0 "profile add for duplicate test" -- profile add --store "$F2STORE" --name "Alpha" --check-host 127.0.0.1
expect 0 "profile add second" -- profile add --store "$F2STORE" --name "Beta" --check-host 127.0.0.1
expect 0 "profile duplicate auto-name" -- profile duplicate "Alpha" --store "$F2STORE"
contains "auto duplicate created Alpha Copy" "Alpha Copy" -- profile list --store "$F2STORE"
expect 0 "profile duplicate auto-name again" -- profile duplicate "Alpha" --store "$F2STORE"
contains "second auto duplicate created Alpha Copy 2" "Alpha Copy 2" -- profile list --store "$F2STORE"
expect 0 "profile duplicate explicit name" -- profile duplicate "Alpha" "Gamma" --store "$F2STORE"
contains "explicit duplicate created Gamma" "Gamma" -- profile list --store "$F2STORE"
expect 2 "profile duplicate existing without replace" -- profile duplicate "Alpha" "Beta" --store "$F2STORE"
expect 0 "profile duplicate existing with replace" -- profile duplicate "Alpha" "Beta" --replace --store "$F2STORE"

# Move testing
expect 1 "profile move bad --to trailing characters" -- profile move "Alpha" --to 2abc --store "$F2STORE"
expect 0 "profile move Alpha to bottom" -- profile move "Alpha" --to bottom --store "$F2STORE"
expect 0 "profile move Alpha to top" -- profile move "Alpha" --to top --store "$F2STORE"
expect 0 "profile move Alpha to 3" -- profile move "Alpha" --to 3 --store "$F2STORE"

# Import Moonlight (1.3)
expect 1 "import-moonlight unknown option" -- profile import-moonlight --bogus --store "$F2STORE"
expect 2 "import-moonlight nonexistent file" -- profile import-moonlight --from "/nonexistent/moonlight.ini" --store "$F2STORE"
MLFILE="$F2DIR/moonlight.ini"
cat > "$MLFILE" <<'EOF'
[hosts]
1\hostname=Living Room Rig
1\mac=00:00:5E:00:53:2A
1\manualaddress=192.0.2.10
1\manualport=47989
1\apps\1\name=Desktop
1\apps\1\hidden=false
size=1
EOF
contains "import-moonlight dry run" "Discovered 1 computer(s)" -- profile import-moonlight --from "$MLFILE" --store "$F2STORE" --dry-run
contains "import-moonlight dry run names host" "Living Room Rig" -- profile import-moonlight --from "$MLFILE" --store "$F2STORE" --dry-run
expect 0 "import-moonlight imports computer" -- profile import-moonlight --from "$MLFILE" --store "$F2STORE"
contains "store has imported computer" "Living Room Rig" -- profile list --store "$F2STORE"
cp "$F2STORE" "$F2DIR/before_skip.json"
contains "import-moonlight skip existing" "Skipped existing profile \"Living Room Rig\"" -- profile import-moonlight --from "$MLFILE" --store "$F2STORE"
total=$((total + 1))
if ! cmp -s "$F2STORE" "$F2DIR/before_skip.json"; then
    failed=$((failed + 1))
    echo "FAILED: store was touched when all Moonlight hosts were skipped"
fi
contains "import-moonlight replace" "Imported 1 computer" -- profile import-moonlight --from "$MLFILE" --store "$F2STORE" --replace
rm -rf "$F2DIR"

# Profile link (1.4.1)
LINKDIR=$(mktemp -d)
LINKSTORE="$LINKDIR/profiles.json"
expect 0 "profile add Living Room PC for link" -- profile add --store "$LINKSTORE" --name "Living Room PC" \
    --check-host 192.0.2.10 --mac "$MAC" --to "$TO" --client moonlight
expect 0 "profile add Always On for link" -- profile add --store "$LINKSTORE" --name "Always On" \
    --check-host 192.0.2.11 --client custom --client-path /usr/bin/true
expect 0 "profile add Headless for link" -- profile add --store "$LINKSTORE" --name "Headless" \
    --check-host 192.0.2.12 --mac "$MAC" --to "$TO" --client none
expect 0 "profile add special chars for link" -- profile add --store "$LINKSTORE" --name "R&D / Lab 100% #2" \
    --check-host 192.0.2.13 --client none

check_exact_link() {
    what=$1
    want=$2
    shift 2
    out=$("$CLI" "$@" 2>/dev/null)
    rc=$?
    total=$((total + 1))
    if [ "$rc" -ne 0 ] || [ "$out" != "$want" ]; then
        failed=$((failed + 1))
        echo "FAILED: $what: exit=$rc stdout='$out' expected='$want'"
    fi
}

check_exact_link "profile link default connect" "wakedeck://connect/Living%20Room%20PC" \
    profile link "Living Room PC" --store "$LINKSTORE"
check_exact_link "profile link canonical casing check" "wakedeck://check/Living%20Room%20PC" \
    profile link "living room pc" --action check --store "$LINKSTORE"
check_exact_link "profile link uppercase action wake" "wakedeck://wake/Living%20Room%20PC" \
    profile link "Living Room PC" --action WAKE --store "$LINKSTORE"
check_exact_link "profile link open" "wakedeck://open/Living%20Room%20PC" \
    profile link "Living Room PC" --action open --store "$LINKSTORE"

out=$("$CLI" profile link "r&d / lab 100% #2" --action check --store "$LINKSTORE" 2>/dev/null)
rc=$?
total=$((total + 1))
case "$rc:$out" in
    0:wakedeck://check\?profile=R%26D%20%2F%20Lab%20100%25%20%232*) ;;
    *) failed=$((failed + 1)); echo "FAILED: profile link query encoding: exit=$rc stdout='$out'" ;;
esac

expect 2 "profile link wake on no-wake profile" -- profile link "Always On" --action wake --store "$LINKSTORE"
contains "profile link wake error mentions waking off" "has waking switched off" -- profile link "Always On" --action wake --store "$LINKSTORE"
expect 2 "profile link open on no-client profile" -- profile link "Headless" --action open --store "$LINKSTORE"
contains "profile link open error mentions no client" "has no client configured" -- profile link "Headless" --action open --store "$LINKSTORE"
expect 2 "profile link unknown profile" -- profile link "Unknown" --store "$LINKSTORE"
contains "profile link unknown error mentions not found" "not found" -- profile link "Unknown" --store "$LINKSTORE"

expect 1 "profile link missing name" -- profile link --store "$LINKSTORE"
expect 1 "profile link extra positional arg" -- profile link "A" "B" --store "$LINKSTORE"
expect 1 "profile link invalid action" -- profile link "Living Room PC" --action bogus --store "$LINKSTORE"
expect 1 "profile link rejects --replace" -- profile link "Living Room PC" --replace --store "$LINKSTORE"
expect 1 "profile link rejects --dry-run" -- profile link "Living Room PC" --dry-run --store "$LINKSTORE"
expect 1 "profile link rejects --mac" -- profile link "Living Room PC" --mac "$MAC" --store "$LINKSTORE"
expect 1 "profile list rejects --action" -- profile list --action connect --store "$LINKSTORE"
rm -rf "$LINKDIR"

# A version 1 store: read as it is, kept once as profiles.v1-backup.json when first replaced.
V1DIR=$(mktemp -d)
V1STORE="$V1DIR/profiles.json"
printf '%s' '{"schemaVersion": 1, "profiles": [{"schemaVersion": 1, "name": "Old PC", "check": {"host": "127.0.0.1"}, "wake": {"mac": "00:00:5E:00:53:2A", "destination": "127.0.0.1"}}]}' > "$V1STORE"
cp "$V1STORE" "$V1DIR/original.json"
contains "version 1 store is listed" "Old PC" -- profile list --store "$V1STORE"
total=$((total + 1))
if [ -e "$V1DIR/profiles.v1-backup.json" ]; then failed=$((failed + 1)); echo "FAILED: reading a version 1 store made a backup"; fi
expect 0 "first save over a version 1 store" -- profile add --store "$V1STORE" --name "New PC" --check-host 127.0.0.1
total=$((total + 1))
if ! cmp -s "$V1DIR/original.json" "$V1DIR/profiles.v1-backup.json"; then failed=$((failed + 1)); echo "FAILED: version 1 backup missing or different"; fi
expect 0 "second save" -- profile remove "New PC" --store "$V1STORE"
total=$((total + 1))
if ! cmp -s "$V1DIR/original.json" "$V1DIR/profiles.v1-backup.json"; then failed=$((failed + 1)); echo "FAILED: version 1 backup was overwritten"; fi
contains "the store is version 3 now" "\"schemaVersion\": 3" -- profile show "Old PC" --store "$V1STORE"
printf '%s' '{"schemaVersion": 4, "profiles": []}' > "$V1DIR/future.json"
cp "$V1DIR/future.json" "$V1DIR/future-original.json"
expect 2 "a version 4 store is refused" -- profile list --store "$V1DIR/future.json"
expect 2 "a version 4 store is not replaced" -- profile add --store "$V1DIR/future.json" --name "X" --check-host 127.0.0.1
total=$((total + 1))
if ! cmp -s "$V1DIR/future.json" "$V1DIR/future-original.json"; then failed=$((failed + 1)); echo "FAILED: a version 4 store was modified"; fi
rm -rf "$V1DIR"

# Version 3 (2.0): wake commands, a backup, qualities, and programs that need approval.
# lacks <description> <text that must not appear> -- <arguments...>
lacks() {
    what=$1
    needle=$2
    shift 3
    out=$("$CLI" "$@" 2>&1)
    total=$((total + 1))
    case "$out" in
        *"$needle"*) failed=$((failed + 1)); echo "FAILED: $what: output contains '$needle'" ;;
    esac
}
V3DIR=$(mktemp -d)
V3STORE="$V3DIR/profiles.json"
expect 0 "profile add with everything new" -- profile add --store "$V3STORE" --name "New PC" --check-host 127.0.0.1 \
    --mac "$MAC" --to 127.0.0.1 --home-device apple-tv --backup-command /usr/bin/true --backup-args "pi@example.net 'wake pc'" \
    --backup-timeout-s 30 --client moonlight --launch stream --app Desktop --ssh-user player \
    --qualities "Home=2560x1440,120fps,80000kbps,hdr=on;Away=1920x1080,60fps,codec=HEVC" --quality away
contains "home device is stored" "\"homeDevice\": \"apple-tv\"" -- profile show "New PC" --store "$V3STORE"
contains "backup is listed" "backup: command /usr/bin/true pi@example.net \"wake pc\" (up to 30 s)" -- profile list --store "$V3STORE"
contains "picked quality is listed" "quality \"Away\" (picked): 1920x1080, 60 fps, codec HEVC" -- profile list --store "$V3STORE"
expect 0 "profile add with a wake command" -- profile add --store "$V3STORE" --name "Command PC" --check-host 127.0.0.1 \
    --wake-command /usr/bin/true --wake-args "a \"b c\"" --backup-local-networks --backup-mac "$MAC"
contains "wake command is listed" "command /usr/bin/true a \"b c\" (up to 20 s), sent once" -- profile list --store "$V3STORE"
expect 0 "client arguments may contain spaces" -- profile add --store "$V3STORE" --name "Args PC" --check-host 127.0.0.1 \
    --client custom --client-path /bin/echo --client-args "-n \"two words\""
contains "client argument with a space is one argument" "\"two words\"" -- profile show "Args PC" --store "$V3STORE"
bad() {
    what=$1
    shift
    expect 1 "$what" -- profile add --store "$V3STORE" --name Bad --check-host 127.0.0.1 "$@"
}
bad "wake command with a relative path" --wake-command wake.sh
bad "wake command with --to" --wake-command /usr/bin/true --mac "$MAC" --to 127.0.0.1
bad "wake arguments without a command" --wake-args x
bad "wake command time limit" --wake-command /usr/bin/true --wake-timeout-s 121
bad "wake arguments with an open quote" --wake-command /usr/bin/true --wake-args "a 'b"
bad "two backups" --mac "$MAC" --to 127.0.0.1 --backup-to 127.0.0.1 --backup-command /usr/bin/true
bad "backup without a main route" --backup-command /usr/bin/true
bad "packet backup without any MAC" --wake-command /usr/bin/true --backup-to 127.0.0.1
bad "home device without a wake" --home-device apple-tv
bad "qualities without stream mode" --client moonlight --qualities "A=60fps"
bad "unknown quality setting" --client moonlight --launch stream --app D --qualities "A=60hz"
bad "unknown picked quality" --client moonlight --launch stream --app D --qualities "A=60fps" --quality B
bad "ssh user that looks like an option" --ssh-user "-x"

printf '%s' '{"schemaVersion": 3, "name": "Foreign PC", "check": {"host": "127.0.0.1"}, "client": {"preset": "custom", "path": "/bin/echo", "arguments": ["one", "two words"]}}' > "$V3DIR/foreign.json"
contains "import says approval is needed" "opens the client: /bin/echo one \"two words\"" -- profile import "$V3DIR/foreign.json" --store "$V3STORE"
contains "importing again still says so" "not approved yet" -- profile import "$V3DIR/foreign.json" --replace --store "$V3STORE"
contains "approve shows the exact command" "opens the client: /bin/echo one \"two words\"" -- profile approve "foreign pc" --store "$V3STORE"
lacks "an approved program is not asked about again" "not approved yet" -- profile import "$V3DIR/foreign.json" --replace --store "$V3STORE"
expect 0 "export a typed program" -- profile export "Args PC" "$V3DIR/args.json" --store "$V3STORE"
lacks "typed programs are approved" "not approved yet" -- profile import "$V3DIR/args.json" --replace --store "$V3STORE"
expect 2 "approve an unknown profile" -- profile approve "Nobody" --store "$V3STORE"
expect 1 "approve without a name" -- profile approve --store "$V3STORE"
expect 0 "import the example" -- profile import "$EXAMPLES/example-profile.json" --store "$V3STORE"
contains "approve with nothing to approve" "no program that needs approval" -- profile approve "Living Room PC (example)" --store "$V3STORE"

# A program that is not approved never starts, whatever command would run it.
printf '#!/bin/sh\n: > "$0.ran"\n' > "$V3DIR/mark"
chmod +x "$V3DIR/mark"
printf '{"schemaVersion": 3, "name": "Marked PC", "check": {"host": "127.0.0.1"}, "wake": {"method": "command", "program": "%s"}, "client": {"preset": "custom", "path": "%s"}}' \
    "$V3DIR/mark" "$V3DIR/mark" > "$V3DIR/marked.json"
expect 0 "import a profile with programs" -- profile import "$V3DIR/marked.json" --store "$V3STORE"
for how in connect wake launch; do
    expect 7 "$how refuses a program that is not approved" -- "$how" --profile "Marked PC" --store "$V3STORE"
    contains "$how names the program" "$V3DIR/mark" -- "$how" --profile "Marked PC" --store "$V3STORE"
done
expect 7 "guided test refuses an unapproved program" -- ready --wake-test --profile "Marked PC" --store "$V3STORE"
expect 0 "launch --dry-run only shows it" -- launch --profile "Marked PC" --store "$V3STORE" --dry-run
expect 0 "wake --dry-run only shows it" -- wake --profile "Marked PC" --store "$V3STORE" --dry-run
total=$((total + 1))
if [ -e "$V3DIR/mark.ran" ]; then failed=$((failed + 1)); echo "FAILED: a program ran without approval"; fi
expect 0 "approve it" -- profile approve "Marked PC" --store "$V3STORE"
expect 0 "wake runs an approved command" -- wake --profile "Marked PC" --store "$V3STORE"
total=$((total + 1))
if [ ! -e "$V3DIR/mark.ran" ]; then failed=$((failed + 1)); echo "FAILED: an approved wake command did not run"; fi
expect 0 "launch opens an approved client" -- launch --profile "Marked PC" --store "$V3STORE"

# wake over routes: commands typed here, and packets to 127.0.0.1 only.
expect 0 "wake by a command" -- wake --wake-command /usr/bin/true
contains "wake by a command does not speak of packets" "This confirms the wake command finished, not that the PC is awake" -- \
    wake --wake-command /usr/bin/true
expect 3 "wake by a command that fails" -- wake --wake-command /usr/bin/false
expect 0 "wake with a backup" -- wake --mac "$MAC" --to 127.0.0.1 --repeat 1 --interval-ms 0 --backup-command /usr/bin/true
expect 3 "wake with a backup that fails" -- wake --mac "$MAC" --to 127.0.0.1 --repeat 1 --interval-ms 0 --backup-command /usr/bin/false
contains "one failed route is only a partial failure" "partly sent" -- \
    wake --mac "$MAC" --to 127.0.0.1 --repeat 1 --interval-ms 0 --backup-command /usr/bin/false
contains "wake dry run names both routes" "Backup route  command /usr/bin/true" -- \
    wake --mac "$MAC" --to "$TO" --backup-command /usr/bin/true --dry-run
expect 1 "wake --profile with a wake flag" -- wake --profile "Marked PC" --store "$V3STORE" --mac "$MAC"
expect 1 "wake --store without --profile" -- wake --store "$V3STORE" --wake-command /usr/bin/true
expect 1 "wake with a backup only" -- wake --backup-command /usr/bin/true
expect 1 "wake does not take --resend-s" -- wake --wake-command /usr/bin/true --resend-s 15
expect 2 "wake an unknown profile" -- wake --profile "Nobody" --store "$V3STORE"
contains "wake help names the routes" "--backup-command" -- wake --help
# The home device is offline in this invented Tailscale status: said, and sent all the same.
printf '#!/bin/sh\necho %s\n' "'{\"BackendState\": \"Running\", \"Peer\": {\"a\": {\"DNSName\": \"apple-tv.example-tailnet.ts.net.\", \"OS\": \"tvOS\", \"Online\": false}}}'" > "$V3DIR/tailscale"
chmod +x "$V3DIR/tailscale"
WAKEDECK_TAILSCALE_CLI="$V3DIR/tailscale"
contains "wake says that the home device is offline" "apple-tv (Apple TV), your home device, offline" -- \
    wake --wake-command /usr/bin/true --home-device apple-tv
expect 0 "wake goes on without the home device" -- wake --wake-command /usr/bin/true --home-device apple-tv
WAKEDECK_TAILSCALE_CLI=/nonexistent/wakedeck-test-tailscale

# Interrupting connect or wake also ends the wake command, which has a process
# group of its own. python3 starts them, because a shell's background jobs ignore Ctrl-C.
if command -v python3 >/dev/null 2>&1; then
    for how in connect wake; do
        for signal in INT TERM; do
            rm -f "$V3DIR/pid"
            total=$((total + 1))
            if ! python3 -I - "$CLI" "$how" "$signal" "$V3DIR/pid" <<'PY'
import os, signal, subprocess, sys, time
cli, how, name, pidfile = sys.argv[1:]
args = [cli, how, "--wake-command", "/bin/sh", "--wake-args", "-c 'echo $$ > \"%s\"; exec sleep 30'" % pidfile]
if how == "connect":
    args += ["--check-host", "127.0.0.1", "--check-port", "1", "--check", "tcp"]
number = getattr(signal, "SIG" + name)
process = subprocess.Popen(args, stdout=subprocess.DEVNULL, preexec_fn=lambda: signal.signal(signal.SIGINT, signal.SIG_DFL))
end = time.time() + 10
while time.time() < end and not (os.path.exists(pidfile) and open(pidfile).read().strip()):
    time.sleep(0.05)
command = int(open(pidfile).read())
process.send_signal(number)
code = process.wait(timeout=10)
try:
    os.kill(command, 0)
    alive = True
    os.kill(command, 9)
except ProcessLookupError:
    alive = False
sys.exit(0 if code == 128 + number and not alive else "exit code %d, command still running: %s" % (code, alive))
PY
            then failed=$((failed + 1)); echo "FAILED: SIG$signal does not end $how in order"; fi
        done
    done
fi
rm -rf "$V3DIR"

# What to stream this one time (2.0). "Moonlight" is /usr/bin/true here.
PLAYDIR=$(mktemp -d)
PLAYSTORE="$PLAYDIR/profiles.json"
cat > "$PLAYDIR/moonlight.ini" <<'EOF'
[hosts]
1\hostname=Some Rig
1\uuid=EXAMPLE-ID
1\manualaddress=127.0.0.1
1\apps\1\name=Desktop
1\apps\1\id=101
1\apps\2\name=Steam Big Picture
1\apps\2\id=202
1\apps\size=2
size=1
EOF
WAKEDECK_MOONLIGHT_PLIST="$PLAYDIR/moonlight.ini"
expect 0 "profile with qualities for one-run choices" -- profile add --store "$PLAYSTORE" --name "Play PC" --check-host 127.0.0.1 \
    --client moonlight --client-path /usr/bin/true --launch stream --app Desktop \
    --qualities "Home=2560x1440,120fps,80000kbps,hdr=on;Away=1920x1080,60fps,hdr=off,codec=HEVC" --quality Home
contains "launch passes the picked quality" "stream 127.0.0.1 Desktop --resolution 2560x1440 --fps 120 --bitrate 80000 --hdr" -- \
    launch --profile "Play PC" --store "$PLAYSTORE" --dry-run
contains "launch with an app and a quality for one run" \
    "stream 127.0.0.1 Steam Big Picture --resolution 1920x1080 --fps 60 --bitrate 20000 --no-hdr --video-codec HEVC" -- \
    launch --profile "Play PC" --store "$PLAYSTORE" --app "steam big picture" --quality away --dry-run
contains "the saved profile keeps its choice" "quality \"Home\" (picked)" -- profile list --store "$PLAYSTORE"
expect 1 "launch with an unknown app" -- launch --profile "Play PC" --store "$PLAYSTORE" --app Notepad --dry-run
contains "an unknown app lists the known ones" "Known apps: Desktop, Steam Big Picture." -- \
    connect --profile "Play PC" --store "$PLAYSTORE" --app Notepad
expect 1 "connect with an unknown app" -- connect --profile "Play PC" --store "$PLAYSTORE" --app Notepad
expect 1 "connect with an unknown quality" -- connect --profile "Play PC" --store "$PLAYSTORE" --quality Best
contains "an unknown quality lists the known ones" "Its qualities: Home, Away." -- \
    connect --profile "Play PC" --store "$PLAYSTORE" --quality Best
expect 1 "connect with an empty app" -- connect --profile "Play PC" --store "$PLAYSTORE" --app ""
contains "link with an app and a quality" "wakedeck://connect/Play%20PC?app=Steam%20Big%20Picture&quality=Away" -- \
    profile link "play pc" --app "steam big picture" --quality away --store "$PLAYSTORE"
expect 2 "link with an unknown app" -- profile link "Play PC" --app Notepad --store "$PLAYSTORE"
expect 1 "link to check with an app" -- profile link "Play PC" --action check --app Desktop --store "$PLAYSTORE"

# A 1.x setup: reading leaves the store alone, its programs stay approved, and
# the first change keeps the old file.
OLDDIR=$(mktemp -d)
OLDSTORE="$OLDDIR/profiles.json"
FIXTURE="$(dirname "$0")/fixtures/profiles-v1.json"
cp "$FIXTURE" "$OLDSTORE"
printf '%s' '{"name": "Foreign PC", "check": {"host": "127.0.0.1"}, "client": {"preset": "custom", "path": "/bin/echo"}}' > "$OLDDIR/foreign.json"
expect 0 "list a 1.x store" -- profile list --store "$OLDSTORE"
total=$((total + 1))
if ! cmp -s "$FIXTURE" "$OLDSTORE"; then failed=$((failed + 1)); echo "FAILED: listing changed a version 1 store"; fi
contains "import into a 1.x store needs approval" "not approved yet" -- profile import "$OLDDIR/foreign.json" --store "$OLDSTORE"
total=$((total + 1))
if ! cmp -s "$FIXTURE" "$OLDDIR/profiles.v1-backup.json"; then failed=$((failed + 1)); echo "FAILED: the 1.x store was not kept"; fi
expect 0 "export a program from before 2.0" -- profile export "Office PC" "$OLDDIR/office.json" --store "$OLDSTORE"
lacks "programs from before 2.0 stay approved" "not approved yet" -- profile import "$OLDDIR/office.json" --replace --store "$OLDSTORE"
rm -rf "$OLDDIR"
# The first thing 2.0 does with a 1.x setup may be to run its client: no question asked.
for version in 1 2; do
    OLDDIR=$(mktemp -d)
    printf '{"schemaVersion": %s, "profiles": [{"schemaVersion": %s, "name": "Old PC", "check": {"host": "127.0.0.1"}, "client": {"preset": "custom", "path": "/usr/bin/true"}}]}' \
        "$version" "$version" > "$OLDDIR/profiles.json"
    expect 0 "a client from a version $version setup starts without asking" -- launch --profile "Old PC" --store "$OLDDIR/profiles.json"
    rm -rf "$OLDDIR"
done

contains "dry run plan line" "10 packets: port 9 x5, port 7 x5, 100 ms apart" -- wake --mac "$MAC" --to "$TO" --dry-run
contains "dry run sends nothing" "nothing was sent" -- wake --mac "$MAC" --to "$TO" --dry-run
contains "dry run hex dump" "FF FF FF FF FF FF 00 00 5E 00 53 2A 00 00 5E 00" -- wake --mac "$MAC" --to "$TO" --dry-run
contains "custom plan line" "6 packets: port 9 x2, port 7 x2, port 12 x2, 0 ms apart" -- \
    wake --mac "$MAC" --to "$TO" --ports 9,7,12 --repeat 2 --interval-ms 0 --dry-run
contains "dash MAC is normalised" "Target MAC    00:00:5E:00:53:2A" -- wake --mac 00-00-5e-00-53-2a --to "$TO" --dry-run
contains "usage error names the option" "unknown option '--bogus'" -- wake --mac "$MAC" --to "$TO" --bogus
contains "usage error names the value" "'nope' is not a valid MAC address" -- wake --mac nope --to "$TO"

# End-to-end runs against loopback ports, when python3 is there to pick a free
# port and to listen on one. Nothing leaves the machine; the wake goes to 127.0.0.1.
if command -v python3 >/dev/null 2>&1; then
    CLOSED=$(python3 -I -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')
    expect 2 "check against a closed loopback port" -- check --host 127.0.0.1 --port "$CLOSED" --kind tcp
    contains "check reports refused" "Not ready: refused" -- check --host 127.0.0.1 --port "$CLOSED" --kind tcp
    expect 2 "connect times out on a closed loopback port" -- \
        connect --check-host 127.0.0.1 --check-port "$CLOSED" --check tcp --poll-s 1 --timeout-s 1
    contains "connect explains the timeout" "What happened" -- \
        connect --check-host 127.0.0.1 --check-port "$CLOSED" --check tcp --poll-s 1 --timeout-s 1
    contains "connect reports the wake request" "Wake request sent: 4 packets to 127.0.0.1" -- \
        connect --check-host 127.0.0.1 --check-port "$CLOSED" --check tcp --poll-s 1 --timeout-s 1 \
        --mac "$MAC" --to 127.0.0.1 --repeat 2 --interval-ms 0

    # Keeping the Mac awake (1.4): while connect waits on a closed loopback port,
    # `pmset -g assertions` (read only) lists an idle-system-sleep hold owned by
    # that process and no display-sleep hold of it; once it has exited, nothing.
    if [ -x /usr/bin/pmset ]; then
        "$CLI" connect --check-host 127.0.0.1 --check-port "$CLOSED" --check tcp --poll-s 1 --timeout-s 5 >/dev/null 2>&1 &
        WAITER=$!
        sleep 2
        HOLDS=$(/usr/bin/pmset -g assertions 2>/dev/null | grep "pid $WAITER(")
        total=$((total + 1))
        case "$HOLDS" in
            *PreventUserIdleSystemSleep*"WakeDeck: Wake & Connect run in progress"*) ;;
            *) failed=$((failed + 1)); echo "FAILED: connect holds no idle-system-sleep assertion while it waits"; echo "$HOLDS" ;;
        esac
        total=$((total + 1))
        case "$HOLDS" in
            *DisplaySleep*) failed=$((failed + 1)); echo "FAILED: connect keeps the display awake"; echo "$HOLDS" ;;
        esac
        wait "$WAITER" 2>/dev/null
        total=$((total + 1))
        if /usr/bin/pmset -g assertions 2>/dev/null | grep -q "pid $WAITER("; then
            failed=$((failed + 1)); echo "FAILED: the hold outlived connect"
        fi
    else
        echo "note: pmset not found; the sleep-hold check was skipped"
    fi

    PORTFILE=$(mktemp)
    # A listener that accepts and closes every connection, so its backlog never fills up.
    python3 -I -c '
import socket, time
s = socket.socket(); s.bind(("127.0.0.1", 0)); s.listen(16); s.settimeout(0.5)
print(s.getsockname()[1], flush=True)
end = time.time() + 30
while time.time() < end:
    try:
        c, _ = s.accept(); c.close()
    except socket.timeout:
        pass
' > "$PORTFILE" &
    LISTENER=$!
    sleep 1
    OPEN=$(cat "$PORTFILE")
    expect 0 "check against an open loopback port" -- check --host 127.0.0.1 --port "$OPEN" --kind tcp
    expect 0 "connect to an open loopback port" -- connect --check-host 127.0.0.1 --check-port "$OPEN" --check tcp
    contains "connect says no wake was needed" "no wake request was needed" -- \
        connect --check-host 127.0.0.1 --check-port "$OPEN" --check tcp --mac "$MAC" --to 127.0.0.1
    expect 0 "connect launches a custom client once ready" -- \
        connect --check-host 127.0.0.1 --check-port "$OPEN" --check tcp --client custom --client-path /usr/bin/true --client-args "{host}"
    contains "connect reports the launch" "Launching custom client true 127.0.0.1" -- \
        connect --check-host 127.0.0.1 --check-port "$OPEN" --check tcp --client custom --client-path /usr/bin/true --client-args "{host}"
    expect 4 "connect fails with exit 4 when the client is missing" -- \
        connect --check-host 127.0.0.1 --check-port "$OPEN" --check tcp --client custom --client-path /nonexistent/wakedeck-client

    # Sunshine's reply with another app open: connect says so and goes on (2.0).
    SUNPORTFILE=$(mktemp)
    python3 -I -c '
import http.server
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        body = (b"<?xml version=\"1.0\"?><root status_code=\"200\"><hostname>PC</hostname><uniqueid>example-id</uniqueid>"
                b"<currentgame>202</currentgame><state>SUNSHINE_SERVER_BUSY</state></root>")
        self.send_response(200); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
    def log_message(self, *a): pass
s = http.server.HTTPServer(("127.0.0.1", 0), H)
print(s.server_address[1], flush=True)
s.timeout = 1
for _ in range(30): s.handle_request()
' > "$SUNPORTFILE" &
    SUNSHINE=$!
    sleep 1
    SUNPORT=$(cat "$SUNPORTFILE")
    contains "connect names the app that is open and goes on" "\"Steam Big Picture\" is open on the PC; going on with \"Desktop\"" -- \
        connect --check-host 127.0.0.1 --check-port "$SUNPORT" --client moonlight --client-path /usr/bin/true --launch stream --app Desktop
    expect 0 "connect with another app open" -- \
        connect --check-host 127.0.0.1 --check-port "$SUNPORT" --client moonlight --client-path /usr/bin/true --launch stream --app Desktop
    lacks "the same app is not mentioned" "is open on the PC;" -- connect --check-host 127.0.0.1 --check-port "$SUNPORT" \
        --client moonlight --client-path /usr/bin/true --launch stream --app "Steam Big Picture"
    kill "$SUNSHINE" 2>/dev/null
    rm -f "$SUNPORTFILE"

    # check --profile and check --all (1.3)
    CHDIR=$(mktemp -d)
    CHSTORE="$CHDIR/profiles.json"
    expect 2 "check --all on empty store" -- check --all --store "$CHSTORE"
    expect 2 "check --profile unknown" -- check --profile "Nope" --store "$CHSTORE"
    expect 0 "profile add closed for check" -- profile add --store "$CHSTORE" --name "Closed PC" \
        --check-host 127.0.0.1 --check-port "$CLOSED" --check tcp
    expect 2 "check --profile against closed port" -- check --profile "Closed PC" --store "$CHSTORE"
    contains "check --profile closed explains" "Not ready: refused" -- check --profile "Closed PC" --store "$CHSTORE"
    expect 2 "check --all with one closed port exits 2" -- check --all --store "$CHSTORE"
    contains "check --all summary 0 of 1" "Summary: 0 of 1 ready" -- check --all --store "$CHSTORE"

    expect 0 "profile add open for check" -- profile add --store "$CHSTORE" --name "Open PC" \
        --check-host 127.0.0.1 --check-port "$OPEN" --check tcp
    expect 0 "check --profile against open port" -- check --profile "Open PC" --store "$CHSTORE"
    contains "check --profile open reports ready" "accepted the connection" -- check --profile "Open PC" --store "$CHSTORE"
    expect 2 "check --all with one open and one closed exits 2" -- check --all --store "$CHSTORE"
    contains "check --all summary 1 of 2" "Summary: 1 of 2 ready" -- check --all --store "$CHSTORE"

    expect 0 "profile remove closed" -- profile remove "Closed PC" --store "$CHSTORE"
    expect 0 "check --all with all open exits 0" -- check --all --store "$CHSTORE"
    contains "check --all summary 1 of 1" "Summary: 1 of 1 ready" -- check --all --store "$CHSTORE"
    rm -rf "$CHDIR"

    kill "$LISTENER" 2>/dev/null
    wait "$LISTENER" 2>/dev/null
    rm -f "$PORTFILE"

    # Learned timing (1.2): a loopback port that opens about 2 s after the run
    # starts, so the run ends ready after its wake request (sent to 127.0.0.1).
    HDIR=$(mktemp -d)
    HSTORE="$HDIR/profiles.json"
    LATE=$(python3 -I -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')
    expect 0 "profile add for learned timing" -- profile add --store "$HSTORE" --name "Late PC" --check-host 127.0.0.1 \
        --check-port "$LATE" --check tcp --mac "$MAC" --to 127.0.0.1 --repeat 1 --interval-ms 0 --resend-s 0
    late_listener() {
        python3 -I -c '
import socket, sys, time
time.sleep(2)
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("127.0.0.1", int(sys.argv[1]))); s.listen(16); s.settimeout(0.5)
end = time.time() + 8
while time.time() < end:
    try:
        c, _ = s.accept(); c.close()
    except socket.timeout:
        pass
' "$LATE" &
        LATE_PID=$!
    }
    late_listener
    out=$("$CLI" connect --profile "Late PC" --store "$HSTORE" --poll-s 1 --timeout-s 20 2>&1)
    rc=$?
    kill "$LATE_PID" 2>/dev/null; wait "$LATE_PID" 2>/dev/null
    total=$((total + 1))
    case "$rc:$out" in
        0:*"Result: ready after wake"*) ;;
        *) failed=$((failed + 1)); echo "FAILED: connect --profile with a late port: exit $rc"; echo "$out" | tail -3 ;;
    esac
    total=$((total + 1))
    if ! grep -q '"late pc"' "$HDIR/history.json" 2>/dev/null; then
        failed=$((failed + 1)); echo "FAILED: history.json beside the store does not hold the run"
    fi
    total=$((total + 1))
    if [ -e "$HDIR/profiles.history.json" ]; then failed=$((failed + 1)); echo "FAILED: history named wrongly"; fi
    late_listener
    out=$("$CLI" connect --profile "Late PC" --store "$HSTORE" --poll-s 1 --timeout-s 20 2>&1)
    kill "$LATE_PID" 2>/dev/null; wait "$LATE_PID" 2>/dev/null
    total=$((total + 1))
    case "$out" in
        *"Last time: 0:0"*) ;;
        *) failed=$((failed + 1)); echo "FAILED: the second run does not say how long the first took"; echo "$out" | head -5 ;;
    esac
    total=$((total + 1))
    if [ "$(grep -c '"ms"' "$HDIR/history.json")" -ne 2 ]; then failed=$((failed + 1)); echo "FAILED: the second run was not recorded"; fi
    total=$((total + 1))
    if [ "$(grep -c '"readyAfterWake"' "$HDIR/runs.json")" -ne 2 ]; then failed=$((failed + 1)); echo "FAILED: runs.json beside the store does not hold both runs"; fi
    # Without a wake configured the run only waits, succeeds, and does not say it was ready all along.
    late_listener
    out=$("$CLI" connect --check-host 127.0.0.1 --check-port "$LATE" --check tcp --poll-s 1 --timeout-s 20 2>&1)
    rc=$?
    kill "$LATE_PID" 2>/dev/null; wait "$LATE_PID" 2>/dev/null
    total=$((total + 1))
    case "$rc:$out" in
        *"already ready"*) failed=$((failed + 1)); echo "FAILED: a run that waited says the service was already ready" ;;
        0:*"Result: ready after waiting"*) ;;
        *) failed=$((failed + 1)); echo "FAILED: connect without a wake to a late port: exit $rc"; echo "$out" | tail -3 ;;
    esac
    expect 0 "profile remove takes the history along" -- profile remove "Late PC" --store "$HSTORE"
    total=$((total + 1))
    if grep -q '"late pc"' "$HDIR/history.json"; then failed=$((failed + 1)); echo "FAILED: the history kept a removed computer"; fi
    total=$((total + 1))
    if grep -q '"Late PC"' "$HDIR/runs.json"; then failed=$((failed + 1)); echo "FAILED: the recent runs kept a removed computer"; fi
    rm -rf "$HDIR"
else
    echo "note: python3 not found; the loopback end-to-end cases were skipped"
fi

rm -rf "$PLAYDIR"
echo "cli_test: $((total - failed))/$total checks passed"
[ "$failed" -eq 0 ]
