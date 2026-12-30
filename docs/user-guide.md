# WakeDeck user guide

WakeDeck checks your PC, tries to wake it if needed, then opens Moonlight when Sunshine answers. The Mac app requires Apple Silicon and macOS 13 or later. See also the [command-line reference](command-line.md) and [upgrade instructions](#upgrading-and-going-back).

## Set up a computer

Start with the PC awake and Sunshine running. Pair Moonlight on your Mac with the PC and try streaming Desktop once. WakeDeck can then offer the apps Moonlight saved.

Choose **File ▸ Set Up a Computer…**.

1. **Pick the PC.** Choose it from Moonlight or Tailscale, or enter its address. Pasting a Sunshine web address uses the host and the default streaming service port, 47989. For a custom port, type `pc.example.net:48000` with your own host and port.
2. **Choose how to wake it.** Use **From this network** when the Mac and PC share a network. Compare the suggested MAC address with the PC's Ethernet address, especially if it also uses Wi-Fi. On Windows, find **Physical address (MAC)** under **Settings ▸ Network & internet ▸ Ethernet**. Choose **It is always on** to skip waking.
3. **Choose what to open.** Pick Desktop, another saved app, or just open Moonlight.
4. **Try it out.** Check that Sunshine answers. For the optional test, put the PC to sleep and wait half a minute before choosing **Test Waking**. WakeDeck checks twice before sending, then times the reply. A quick reply can mean the PC was already awake. Choose **Add Computer** to save.

Use **File ▸ Edit Computer…** for changes or **New Computer…** for manual setup. **More options** includes ports, time limits, repeat interval, SSH user and notes. You can check a TCP port instead of Sunshine or leave out the client to stop when the service answers. For a custom client, use a full path. In its arguments, `{host}` becomes the address you check.

## Wake from another network

Use the PC's Tailscale name as the **check address** to reach it while awake. To wake it while asleep, enable Wake-on-LAN on the PC and use wired Ethernet if possible.

1. Set up an always-on device such as an Apple TV to advertise your home network through Tailscale. Approve the route in Tailscale.
2. In setup, choose **Through a device at home** and check the destination beside the device. For example, a PC on `192.168.1.0/24` uses the broadcast address `192.168.1.255`. The usual UDP ports are 9 and 7. The device name helps WakeDeck report problems. The destination determines where packets go.
3. Test from another network, such as a phone hotspot. Some routers block broadcasts. If the Mac's current network uses the same addresses as home, packets may stay there.

**With my own command** runs a program on the Mac. Enter its full path and quote arguments containing spaces. Commands run once by default. Change **Send again every** only if safe to repeat. In **More options**, **Also try a second way to wake it** starts both routes together. Backup commands run only once.

Saving a program you entered approves its path and arguments. Upgrading keeps programs from the older list approved on this Mac. Imported profiles need separate approval for unfamiliar commands, custom clients or explicit Moonlight paths. Read every argument before choosing **Allow**. Choose **Don't Allow** if in doubt. Links cannot grant permission.

## Before you leave

**Run ▸ Ready to Leave…** checks without waking the PC. Review **Check** and **Unknown** items, including Tailscale logins expiring within 45 days, the home device, route, pairing, Sunshine and recent wake results. A second wake method is optional. Having only one does not count against readiness. Use **Check again** after a change.

For a real test, put the PC to sleep, wait half a minute and choose **Start wake test**. Leave the window open. WakeDeck tries to wake the PC, times the response and checks again three minutes later. Moonlight stays closed.

## Connect and play

Select the computer and click **Connect**. If Sunshine answers straight away, WakeDeck skips the wake request. The usual wait limit is two minutes. Network wake requests repeat every 15 seconds by default. WakeDeck checks more often around the usual wake time. **Show details** opens the timeline. Press **Esc** to cancel while available.

- Use the **menu beside Connect** to pick another app for this run. If another app is open on the PC, you may be able to resume it. Save any work before allowing Moonlight to close it.
- Choose **Quality** manually for this run. To create presets, edit a streaming computer and choose **Add Home and Away**. Home uses Moonlight's settings. Away starts at 1080p, 60 fps, 20 Mbps and HDR off. If you leave resolution or frame rate unspecified, Moonlight uses its saved settings to calculate any unspecified bitrate.
- Use **More** to check, wake or open Moonlight separately. **Run ▸ Check All Computers** checks the whole list.
- **File ▸ Connect on Launch** marks one PC. Cancel the three-second countdown or hold Option as WakeDeck opens to skip it once. The Dock menu offers saved computers and available apps for the marked PC.
- **File ▸ Copy Link** provides a link for Shortcuts or a bookmark. For example, `wakedeck://connect/Living%20Room%20PC?app=Desktop&quality=Away` needs a known Desktop app and a saved Away preset.
- **Run ▸ Notify When Ready** reports results while you use another app.

## After playing

Put the PC to sleep inside the stream if you want it to sleep. WakeDeck never sends a sleep command.

After **Connect**, when a client WakeDeck started closes, **Run ▸ Check After Playing** checks for up to two minutes. Several missed replies on a stable connection suggest the PC is asleep. **Run ▸ Quit When Client Closes** quits WakeDeck after the check. Both options start enabled. Choose **Quit now** to skip the wait or **Keep WakeDeck open** to cancel the pending quit. If the check is still underway, this also stops the check.

WakeDeck watches only a client it started. If the client closes in under 20 seconds, WakeDeck stays open to help troubleshoot. For Moonlight, choose **Show Moonlight's log**.

## Troubleshooting

| What you see | What to check |
| --- | --- |
| Wake request sent but nothing answers | Confirm the Ethernet MAC address, Wake-on-LAN settings and destination. Sending a packet or finishing a command cannot confirm that the PC woke. |
| The PC answers but Sunshine does not | Check Sunshine on the PC. If SSH is set up, enter **SSH user** in the editor. When offered, **Open Terminal** opens the connection and **Copy command** copies a Windows service restart command. Review it before running it yourself. |
| Stream uses a relay | A relay can add delay. Try a lower data rate. |
| Inconsistent results | **Run ▸ Recent Runs…** shows the last 50 runs on this Mac. Filter by computer to compare wait times, outcomes and available after-play details. |

For a read-only Windows report, choose **Help ▸ Save Windows PC Check…**. Transfer the file to the PC, review it and open PowerShell in its folder. Run `.\WakeDeck-PC-Check.ps1`. Review the **CHECK** and **UNKNOWN** lines.

## Upgrading and going back

**Help ▸ Check for Updates…** asks GitHub for the latest release. **Check for Updates Daily** is off by default. Install updates manually.

WakeDeck keeps computers, wake history and preferences when upgrading. The folder `~/Library/Application Support/WakeDeck/` contains `profiles.json`, `history.json`, `runs.json` and `approvals.json`. **File ▸ Export Profile…** exports one computer. Check exported addresses, notes and program arguments before sharing the file. Use **Import Profile…** to bring it back. See the [example profile](../examples/example-profile.json).

Opening a valid older list preserves it. The first save in format 3 keeps the older file beside it as `profiles.v1-backup.json` or `profiles.v2-backup.json`. WakeDeck never replaces an existing backup. Review warnings about skipped entries before saving. External changes reload when idle. After a conflicting edit, check both versions of the computer before deleting either.

### Return to 1.4.1 after saving in 2.0

1. Quit WakeDeck and close any running WakeDeck command-line tools. In Finder press **Shift-Command-G** and enter `~/Library/Application Support/WakeDeck/`.
2. Keep a copy of the folder. Rename the current `profiles.json` to `profiles.v3-saved.json`.
3. Duplicate the appropriate older backup and name the duplicate `profiles.json`. Check its date if you have several backups. Changes made after the backup will be absent.
4. Open [WakeDeck 1.4.1](https://github.com/MattB4906/wakedeck/releases/tag/wakedeck-v1.4.1) while holding Option. Check your computer and settings before connecting.
