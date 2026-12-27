# User guide

How WakeDeck works and how to use the app. For Terminal commands, see the [command-line reference](command-line.md).

## How waking works

A magic packet is a UDP datagram of 102 bytes: six `0xFF` bytes followed by the target's MAC address repeated sixteen times. A sleeping PC has no working IP address. Its network card watches the wire for that pattern and powers the machine on, so the packet must arrive on the PC's own network segment, which normally means a broadcast on that LAN.

- **Same network.** Your Mac and the PC share a Wi-Fi or Ethernet network: send to the network's broadcast address, for example `192.168.1.255`, and the card sees it. From 1.2.0, **Every local network this Mac is on** finds those broadcast addresses by itself each time, so the same profile works on whichever home network the Mac is connected to. Most Wi-Fi adapters cannot wake a powered-off machine; Ethernet usually can.
- **From elsewhere.** The internet and VPNs route packets to running hosts and do not carry LAN broadcasts, and a sleeping PC is not on your VPN at all. Something always on inside the home network has to emit the broadcast for you: a router with a wake feature or a port forward to the PC's reserved address, or a small always-on device (a Raspberry Pi, a NAS) that relays the packet. WakeDeck sends to whatever destination you configure and does not assume how it reaches the PC.

Once the PC is up, a VPN such as Tailscale gives it a stable address from anywhere. That address is what the readiness check uses, and what Moonlight connects to.

## Using the app

First time: open WakeDeck and click **Add…**. Give the computer a name. In **Wake**, enter its MAC address and choose where the wake request goes: **A specific address**, usually the broadcast address of its network, or, when the Mac is on the same network as the computer, **Every local network this Mac is on**; the ports and counts default to 9 and 7, five packets each, and **Send again every** to 15 seconds while WakeDeck waits (**Only once** turns that off). In **Check**, choose Sunshine or a TCP port and enter the computer's Tailscale name or address. In **Connect**, choose Moonlight and either "Open Moonlight" or "Start streaming an app" with the app's name as Moonlight shows it, for example Desktop. **Choose from Moonlight…** can fill in the name from Moonlight's saved apps. If Moonlight has no saved apps or its settings are unavailable, the editor explains why and leaves your entry intact. The three Test buttons tell you at once whether the packets left, whether the service answers right now, and whether the client was found. Click OK. The profile is saved in `~/Library/Application Support/WakeDeck/profiles.json`.

Every day: select the computer and click **Wake & Connect**, or double-click it. If the service is already ready, the client opens within a second and the timeline says no wake was needed. If the computer is asleep, the timeline shows the check, the wake request with its time, the checks that follow, the moment the service answered, and the launch. If nothing answers in the configured time, the **What happened** box says exactly what was observed and what that usually means.

For one-click connections, mark your usual computer with **File ▸ Connect on Launch** and open WakeDeck from the Dock or Finder. The countdown runs once per launch. Cancel it to keep the app open for editing, or hold Option while it opens. To use a link in a Shortcut, Stream Deck button or bookmark, select the computer and copy the action from **File ▸ Copy Link**. A Wake & Connect link for the example computer looks like `wakedeck://connect/Living%20Room%20PC`.

When you are done: put the PC to sleep or close the client. With **Run ▸ Quit When Client Closes** checked, the default, WakeDeck quits as soon as the client it opened has closed, so nothing is left running on your Mac: in streaming mode when the stream has ended and Moonlight has exited, in "Open Moonlight" mode when you quit Moonlight, which otherwise stays on its list of PCs. Uncheck it to keep WakeDeck open; the choice is remembered.

While you wait: you can switch to another application. Wake & Connect keeps the Mac from idle sleep until the run ends, including when you extend the wait. Cancelling the run or closing the window releases the hold. The bar in the **This run** box and on the Dock icon shows how long WakeDeck has been waiting and the limit, or, once WakeDeck has seen the computer wake a few times, how long it usually takes, and with **Run ▸ Notify When Ready** checked, the default, a notification says how the run ended: ready, no answer, wake request not sent, or ready with the client not opened. The first time a notification is due, macOS asks whether WakeDeck may show notifications; you can change the answer later in **System Settings ▸ Notifications ▸ WakeDeck**. Uncheck the menu item to have no notifications from WakeDeck at all; the choice is remembered.

## Wake & Connect, step by step

1. **Tailscale.** Only for a Tailscale host: read Tailscale's status on this Mac (at most 3 seconds). Not connected ends the run here; connected adds what Tailscale shows about the computer; no answer from the tool changes nothing.
2. **Check.** Ask the service once. For Sunshine that is an HTTP `GET /serverinfo` on port 47989, the same request Moonlight uses to show a PC as online; the reply is XML with the host name and a state such as `SUNSHINE_SERVER_FREE`, and a reply that is not Sunshine's counts as *not ready*. For any other service it is a plain TCP connection to its port.
3. **Wake.** If the service did not answer and a wake is configured, send the magic packets. "Wake request sent" is reported as its own event, followed by what is usual for this computer once WakeDeck has seen it wake.
4. **Wait.** Check again every few seconds (default 3 s) until the service answers or the limit (default 2 minutes) runs out. Meanwhile the wake request is sent again every 15 seconds by default; a resend that fails is reported and the wait goes on, and one still under way when the service answers is ignored. Each check is classified:
   - *refused*: something at that address refused the connection, usually the computer itself, awake but with the service not listening yet;
   - *timed out* or *unreachable*: nothing answered, so the computer is still off, or not reachable from here;
   - *name not resolved*: the host name could not be turned into an address, often a VPN that is not connected;
   - *not ready*: something answered on the port, but not with the expected reply.
5. **Launch.** Open the client configured for this computer. A computer without a client stops at "ready".

When the wait runs out, the summary says exactly what was observed, for example "40 checks, 40 timed out", when the wake request was sent, and what that pattern usually means. If the host looks like a Tailscale address it says so, and adds what Tailscale itself shows at that moment. The text never claims the computer is on or off as WakeDeck's own finding; it says what answered and what did not, and what Tailscale reports, in Tailscale's name.

A typical run as the timeline shows it, with placeholder values:

```
22:41:05  Tailscale is connected; it shows living-room-pc offline, last seen 3 h ago
22:41:05  Checking Sunshine at living-room-pc.example-tailnet.ts.net:47989
22:41:07  Not ready: timed out (no answer within 2000 ms)
22:41:07  Wake request sent: 10 packets to 192.168.1.255 (ports 9 x5, 7 x5)
22:41:07  Usually ready about 0:30 after the wake request (last 5 runs)
22:41:07  Waiting for Sunshine at living-room-pc.example-tailnet.ts.net:47989 (up to 2:00)
22:41:12  Check 2: timed out (waiting 0:07 of 2:00)
22:41:17  Check 3: timed out (waiting 0:12 of 2:00)
22:41:22  Wake request sent again (2nd time): 10 packets to 192.168.1.255 (ports 9 x5, 7 x5)
22:41:37  Wake request sent again (3rd time): 10 packets to 192.168.1.255 (ports 9 x5, 7 x5)
22:41:48  Sunshine at living-room-pc.example-tailnet.ts.net:47989 ready: hostname LIVING-ROOM-PC, state free (after 0:43)
22:41:48  Launching Moonlight, stream "Desktop" on living-room-pc.example-tailnet.ts.net
22:41:48  Launched Moonlight, stream "Desktop" on living-room-pc.example-tailnet.ts.net (process 48213)
22:41:48  Watching Moonlight, stream "Desktop" on living-room-pc.example-tailnet.ts.net (process 48213) — WakeDeck will quit when it closes
```

## Opening the client

Moonlight has two launch modes. **Open** asks the system to open the application bundle, or to bring it to the front if it is already running, exactly as a double click in Finder would. **Stream** runs Moonlight's own executable with `stream <host> <app>`, Moonlight's command-line form, so the stream starts without any clicking; the executable is run directly because arguments handed to an already-running application are not delivered to it. A **custom** client is an absolute path to an executable or a .app bundle plus optional arguments; a bundle without arguments is opened, anything with arguments is run, and `{host}` in an argument becomes the computer's address. The host used is the one the service check used, so the client connects to the same address that just answered. Moonlight is found through Launch Services by its bundle identifier, then in /Applications and ~/Applications, or at the path saved in the profile.

For **Quit When Client Closes**, the launcher reports which process it started. An executable that WakeDeck runs, in stream mode or as a custom client, is that process. An opened bundle is the process the system started for it, unless a copy with the same bundle identifier was already running before WakeDeck asked: then the system only brought that copy to the front and started nothing. The launcher still reports the running copy's process, and the window watches it only if it is the very process WakeDeck started earlier, which it follows for as long as it lives; a copy you opened yourself is never watched, and WakeDeck stays open when it closes.

## Saved profiles

A profile is the whole configuration of one computer. The file is plain JSON, one object per profile inside a `profiles` list, and looks like the example below (shortened). Every field has a default except the name and the check host, and every value is validated when the file is read, so a mistyped MAC address, port or field name is reported by name instead of producing a half-configured computer. The client settings follow one set of rules whether they come from the app, a file or the command line: a custom client needs an absolute path, streaming needs the name of the app, and those options apply to the client they belong to.

```json
{
    "name": "Living Room PC (example)",
    "wake":  { "mac": "00:00:5E:00:53:2A", "destinationMode": "address", "destination": "192.168.1.255",
               "ports": [9, 7], "repeat": 5, "intervalMs": 100, "resendSeconds": 15 },
    "check": { "kind": "sunshine", "host": "living-room-pc.example.net", "port": 47989, "timeoutMs": 2000 },
    "pollIntervalMs": 3000,
    "overallTimeoutMs": 120000,
    "client": { "preset": "moonlight", "launchMode": "stream", "appName": "Desktop" }
}
```

`destinationMode` is `"address"` (the default) or `"localNetworks"`; with `"localNetworks"` the `destination` is not used: one left in the file, for example after changing only the mode by hand, is ignored and written back empty. On the command line `--to` and `--local-networks` still exclude each other. `resendSeconds` is 0 (send once) or 5 to 600, default 15.

The file format has a version. WakeDeck 1.2 writes version 2, the store and every profile in it, which adds `destinationMode` and `resendSeconds`; it reads version 1 files, from WakeDeck 1.0 and 1.1, with those two at their defaults. Because 1.0 and 1.1 refuse version 2 files, the first save that replaces a version 1 file first copies it to `profiles.v1-backup.json` in the same folder; that copy is made once and never overwritten, so it stays the file the older versions can read. To go back to 1.1, quit WakeDeck and rename `profiles.v1-backup.json` to `profiles.json` (computers added since are then missing). Exported profiles are version 2 too. Connect on Launch is a WakeDeck application setting, so the mark does not travel with an exported profile.

A few rules protect the file. It is written atomically, so a crash while saving leaves the previous version intact. A file that is not valid JSON, or has no profiles list, is renamed to `profiles.json.corrupt-<date>` (never overwriting an earlier one) and WakeDeck starts with an empty list, telling you where the old file went. A file whose `schemaVersion` is newer than this WakeDeck understands is refused and not modified, and so is an exported single profile mistaken for a store or a file that cannot be read: nothing is ever saved over such a file, so while it is in place the app refuses to add, change or remove computers and says why. Single unreadable entries are skipped with a warning and one copy of the original file is kept beside it.

## Limits worth knowing

- Apple Silicon only in the published disk image; Intel Macs would need a universal build that has not been tested.
- Updates are downloaded by hand.
- Connect on Launch starts when you open WakeDeck. The mark is limited to one computer and the countdown is fixed at three seconds.
- The app picker fills the stream app name. Resolution, bitrate and other stream settings remain in Moonlight.
- The existing command-line commands cover waking, checking, connecting, launching and managing profiles, including `wakedeck-cli profile link` for `wakedeck://` URLs. Connect on Launch remains an app setting.
- WakeDeck opens from Finder, the Dock or a link. It does not add a menu-bar item or start at login.
- Stream mode runs Moonlight's executable directly, so the arguments always arrive even if Moonlight is already open; a second Moonlight window may then appear until the first is closed.
- Quit When Client Closes watches only the client process WakeDeck started. In Open mode with a Moonlight already running that WakeDeck did not open, WakeDeck stays open; a custom client that hands its work to another program and exits at once makes WakeDeck quit at that moment, so turn the option off for such a client. If the client closes while a file dialog (Import, Export or Locate client) is open, WakeDeck quits once that dialog is closed.
- Tailscale awareness reads what Tailscale's own tool reports on this Mac; while the editor provides a "Choose from Tailscale…" button to pick a peer's host, WakeDeck cannot tell why an offline device is unreachable.
- IPv4 only. SecureOn passwords are not supported. "Every local network" sends only on networks this Mac is on; it cannot reach a computer behind a VPN or on another network.
- macOS only, by design: the client launcher uses Launch Services and NSWorkspace.
- Development builds against Homebrew's Qt run only on the macOS version Homebrew built Qt for; the published disk image uses Qt's official binaries and runs on macOS 13 and later.
