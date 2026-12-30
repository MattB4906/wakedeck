#!/bin/sh
# Checks the text of WakeDeck-PC-Check.ps1. It cannot run on a Mac without
# PowerShell; when `pwsh` is installed its parser is asked too.
# Usage: pc_check_script.sh path/to/WakeDeck-PC-Check.ps1
script="$1"
failures=0
checks=0

expect() {  # expect "what" command...
  what="$1"
  shift
  checks=$((checks + 1))
  if ! "$@"; then
    echo "FAIL: $what"
    failures=$((failures + 1))
  fi
}
# The script without its help text and comment lines.
code() { sed -e '/^<#/,/^#>/d' -e '/^ *#/d' "$script"; }
has() { grep -qF -- "$1" "$script"; }
lacks() { ! code | grep -nEi -- "$1"; }
ascii_only() { ! LC_ALL=C grep -n '[^ -~]' "$script"; }
balanced() {  # same number of both characters, outside comments
  opened=$(code | tr -cd "$1" | wc -c)
  closed=$(code | tr -cd "$2" | wc -c)
  [ "$opened" -eq "$closed" ]
}

expect "the script exists and is not empty" test -s "$script"
expect "only plain ASCII, which PowerShell 5.1 reads correctly" ascii_only
expect "asks for PowerShell 5.1" has "#Requires -Version 5.1"
expect "does not ask for administrator rights" lacks 'RunAs'
expect "braces are balanced" balanced '{' '}'
expect "parentheses are balanced" balanced '(' ')'

# Reads only: no cmdlet that changes, starts, sends or runs text as code.
expect "no changing cmdlets" lacks '(^|[^a-z-])(set|enable|disable|remove|start|stop|restart|clear|rename|move|copy|register|unregister|install|uninstall|export|send|resolve|add)-[a-z]*(item|property|content|service|process|adapter|computer|csv|module|cim|dns|mail)'
expect "no cmdlets that run text or use the network" lacks 'invoke-(expression|command|web|rest|cim|wmi)|new-(item|service|net|cim)|out-file|test-(connection|net)|net\.webclient'
expect "no writing to files or the registry" lacks '[^=-]>[^=&]|tee-object|writeall|setvalue|deletevalue|createsubkey'
expect "powercfg is only asked" lacks '/(change|setac|setdc|setactive|hibernate|import|delete|deviceenablewake|devicedisablewake)'
expect "Tailscale is only asked" lacks "tool '(up|down|set|login|logout|switch)"
expect "nothing private is read" lacks 'COMPUTERNAME|USERNAME|USERPROFILE|SerialNumber|MacAddress|PermanentAddress|NetworkAddress|TailscaleIPs|HostName|DNSName|IPAddress'

for topic in MSFT_NetAdapter '*WakeOnMagicPacket' WakeSourceType "'/a'" HiberbootEnabled SunshineService \
             "'Tailscale'" ForceDaemon KeyExpiry 7bc4a2f9-d8fc-4469-b07b-33eb785aaca0 PowerLineStatus; do
  expect "covers $topic" has "$topic"
done

if command -v pwsh >/dev/null 2>&1; then
  parses() {
    WAKEDECK_SCRIPT="$script" pwsh -NoProfile -Command '$e = $null; $null = [System.Management.Automation.Language.Parser]::ParseFile($env:WAKEDECK_SCRIPT, [ref]$null, [ref]$e); $e; exit $e.Count'
  }
  expect "PowerShell's own parser accepts it" parses
else
  echo "note: pwsh is not installed, so only the text was checked"
fi

echo "$checks checks, $failures failures"
[ "$failures" -eq 0 ]
