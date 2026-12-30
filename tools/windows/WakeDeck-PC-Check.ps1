#Requires -Version 5.1
<#
.SYNOPSIS
    Shows whether this Windows PC is ready to be woken and streamed to with WakeDeck.

.DESCRIPTION
    Run this on the gaming PC, not on the Mac. It only reads settings and changes
    nothing. Every line starts with OK, CHECK or UNKNOWN, followed by one sentence.
    It sends nothing anywhere, and it shows no computer or user name, no network
    or hardware address and no serial number.

    To run it, open PowerShell in the folder with this file and type:

        powershell -NoProfile -ExecutionPolicy Bypass -File .\WakeDeck-PC-Check.ps1

    A normal window is enough. Run as administrator, it can answer a few more lines.

.NOTES
    Answers are read from CIM, the registry, the event log's data fields and
    numbers wherever Windows offers them, so that it works in every language.
    This file is plain ASCII on purpose: PowerShell 5.1 misreads anything else.
#>

$ErrorActionPreference = 'Stop'
$invariant = [System.Globalization.CultureInfo]::InvariantCulture

# ---- Helpers ----------------------------------------------------------------

function Show-Result([string]$State, [string]$Title, [string]$Text) {
    '{0,-8} {1}: {2}' -f $State, $Title, $Text
}

# Runs one check; whatever goes wrong inside becomes a single UNKNOWN line.
function Invoke-Check([string]$Title, [scriptblock]$Check) {
    try {
        & $Check
    } catch {
        Show-Result 'UNKNOWN' $Title 'Windows did not let this script read it.'
    }
}

# A value from the registry, or $null when the key or the value is not there.
function Read-RegistryValue([string]$Path, [string]$Name) {
    try {
        $key = Get-Item -LiteralPath $Path
        return $key.GetValue($Name, $null)
    } catch {
        return $null
    }
}

# Runs a tool without a window and gives up after ten seconds.
# Returns its text, or $null when it is missing, fails or does not answer.
function Read-ToolText([string]$Tool, [string]$Arguments, [switch]$Utf8) {
    try {
        if (-not (Test-Path -LiteralPath $Tool)) { return $null }
        $info = New-Object System.Diagnostics.ProcessStartInfo
        $info.FileName = $Tool
        $info.Arguments = $Arguments
        $info.UseShellExecute = $false
        $info.CreateNoWindow = $true
        $info.RedirectStandardOutput = $true
        $info.RedirectStandardError = $true
        if ($Utf8) { $info.StandardOutputEncoding = [System.Text.Encoding]::UTF8 }
        $process = [System.Diagnostics.Process]::Start($info)
        $output = $process.StandardOutput.ReadToEndAsync()
        $errors = $process.StandardError.ReadToEndAsync()
        if (-not $process.WaitForExit(10000)) {
            $process.Kill()
            return $null
        }
        $null = $errors.Wait(2000)
        if (-not $output.Wait(2000) -or $process.ExitCode -ne 0) { return $null }
        return $output.Result
    } catch {
        return $null
    }
}

# Device names without what differs between two ways of listing them: the
# numbering of equal devices, letters outside ASCII, capitals.
function Get-PlainName([string]$Name) {
    $plain = $Name -replace '[^\x20-\x7E]', ''
    $plain = $plain.Trim() -replace '\s*\(\d{3}\)$', '' -replace '\s*#\d+$', ''
    return $plain.Trim().ToLowerInvariant()
}

function Format-Minutes([long]$Seconds) {
    if ($Seconds -lt 60) { return "$Seconds seconds" }
    $minutes = [math]::Round($Seconds / 60)
    if ($minutes -eq 1) { return '1 minute' }
    return "$minutes minutes"
}

if ($env:OS -ne 'Windows_NT') {
    'This script is for the Windows PC you stream from. Nothing was checked.'
    exit 1
}

$isAdmin = $false
try {
    $principal = New-Object System.Security.Principal.WindowsPrincipal([System.Security.Principal.WindowsIdentity]::GetCurrent())
    $isAdmin = $principal.IsInRole([System.Security.Principal.WindowsBuiltInRole]::Administrator)
} catch { }

$powercfg = Join-Path $env:SystemRoot 'System32\powercfg.exe'

'WakeDeck PC check. It only reads settings and changes nothing.'
if ($isAdmin) {
    'Running as administrator.'
} else {
    'Running without administrator rights; lines that need them say so.'
}
''

# ---- How the PC can sleep ---------------------------------------------------

# "powercfg /a" prints two lists, first what is available, then what is not.
# The headings are translated and start at the left edge; the entries are
# indented, and "S3" or "S0" is written the same in every language.
$hasS3 = $null
$hasS0 = $null
$sleepText = Read-ToolText $powercfg '/a'
if ($sleepText) {
    $headings = 0
    $available = @()
    foreach ($line in ($sleepText -split '\r?\n')) {
        if ($line.Trim() -eq '') { continue }
        if ($line -match '^\S') { $headings++; continue }
        if ($headings -eq 1) { $available += $line }
    }
    if ($headings -ge 1) {
        $joined = $available -join "`n"
        $hasS3 = $joined -match '(?<![A-Za-z0-9])S3(?![0-9])'
        $hasS0 = $joined -match '(?<![A-Za-z0-9])S0(?![0-9])'
    }
}

# ---- Network adapters -------------------------------------------------------

$adapterNames = @()

Invoke-Check 'Network adapters' {
    # Real, visible adapters only; 10 is Bluetooth.
    $all = @(Get-CimInstance -Namespace 'root/StandardCimv2' -ClassName 'MSFT_NetAdapter' |
        Where-Object { $_.HardwareInterface -and -not $_.Virtual -and -not $_.Hidden -and $_.NdisPhysicalMedium -ne 10 })
    $script:adapterNames = @($all | ForEach-Object { Get-PlainName $_.InterfaceDescription })
    $connected = @($all | Where-Object { $_.MediaConnectState -eq 1 })
    if ($all.Count -eq 0) {
        Show-Result 'UNKNOWN' 'Network adapters' 'Windows listed no network adapter.'
        return
    }
    if ($connected.Count -eq 0) {
        Show-Result 'CHECK' 'Network adapters' 'No adapter is connected, so plug in the network cable and run this again.'
        return
    }

    # Which devices may wake the PC: by device id (needs administrator rights),
    # otherwise by name from powercfg.
    $wakeById = $null
    try {
        $wakeById = @(Get-CimInstance -Namespace 'root/wmi' -ClassName 'MSPower_DeviceWakeEnable')
    } catch { }
    $armedText = Read-ToolText $powercfg '/devicequery wake_armed'
    $armedNames = $null
    if ($null -ne $armedText) {
        $armedNames = @($armedText -split '\r?\n' | Where-Object { $_.Trim() -ne '' } | ForEach-Object { Get-PlainName $_ })
    }

    $classKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e972-e325-11ce-bfc1-08002be10318}'
    $driverKeys = @(Get-ChildItem -LiteralPath $classKey -ErrorAction SilentlyContinue |
        Where-Object { $_.PSChildName -match '^\d{4}$' })

    foreach ($adapter in $connected) {
        $name = $adapter.InterfaceDescription
        if ($adapter.NdisPhysicalMedium -eq 9) {
            Show-Result 'CHECK' $name 'This is Wi-Fi, and waking over Wi-Fi often fails, so use a network cable if you can.'
        }

        $mayWake = $null
        if ($wakeById -and $adapter.PnPDeviceID) {
            $match = @($wakeById | Where-Object {
                $_.InstanceName -and $_.InstanceName.StartsWith($adapter.PnPDeviceID, [StringComparison]::OrdinalIgnoreCase) })
            if ($match.Count -gt 0) { $mayWake = [bool]$match[0].Enable }
        }
        if ($null -eq $mayWake -and $null -ne $armedNames) {
            $mayWake = $armedNames -contains (Get-PlainName $name)
        }
        if ($null -eq $mayWake) {
            Show-Result 'UNKNOWN' "$name, may wake the PC" 'Windows did not say; run this as administrator to find out.'
        } elseif ($mayWake) {
            Show-Result 'OK' "$name, may wake the PC" 'Windows lets this adapter wake the PC.'
        } else {
            Show-Result 'CHECK' "$name, may wake the PC" 'In Device Manager, open the adapter, choose Power Management and tick "Allow this device to wake the computer".'
        }

        # The driver's own settings, as numbers in the registry: 1 is on.
        $magic = $null
        $modern = $null
        foreach ($key in $driverKeys) {
            if ([string]$key.GetValue('NetCfgInstanceId') -eq [string]$adapter.InterfaceGuid) {
                $magic = $key.GetValue('*WakeOnMagicPacket')
                $modern = $key.GetValue('*ModernStandbyWoLMagicPacket')
                break
            }
        }
        if ($null -eq $magic -and $isAdmin) {
            try {
                # The names of these values are the same in every language.
                $setting = [string](@(Get-NetAdapterPowerManagement -InterfaceDescription $name)[0].WakeOnMagicPacket)
                if ($setting -eq 'Enabled') { $magic = '1' }
                if ($setting -eq 'Disabled') { $magic = '0' }
            } catch { }
        }
        $title = "$name, Wake on Magic Packet"
        if ([string]$magic -eq '1') {
            Show-Result 'OK' $title 'It is on.'
        } elseif ([string]$magic -eq '0') {
            Show-Result 'CHECK' $title 'It is off; turn it on in Device Manager under the adapter''s Advanced settings.'
        } elseif ($isAdmin) {
            Show-Result 'UNKNOWN' $title 'The driver does not show this setting; the driver from the maker of the PC or adapter often does.'
        } else {
            Show-Result 'UNKNOWN' $title 'The driver does not show this setting here; run this as administrator to look further.'
        }
        if ($hasS0 -and [string]$modern -eq '0') {
            Show-Result 'CHECK' "$name, waking from modern standby" 'It is off; turn on the Modern Standby Wake on Magic Packet setting next to the other one.'
        }
    }
    $others = $all.Count - $connected.Count
    if ($others -gt 0) {
        "         (Not connected and not checked: $others more.)"
    }
}

# ---- Sleep ------------------------------------------------------------------

Invoke-Check 'Sleep' {
    if ($null -eq $hasS3) {
        Show-Result 'UNKNOWN' 'Sleep' 'Windows did not list the ways this PC can sleep.'
    } elseif ($hasS3) {
        Show-Result 'OK' 'Sleep' 'The PC has normal sleep (S3), which works best with wake requests.'
    } elseif ($hasS0) {
        Show-Result 'CHECK' 'Sleep' 'The PC has modern standby (S0) only, and not every PC wakes from it over the network, so try it at home first.'
    } else {
        Show-Result 'CHECK' 'Sleep' 'The PC offers no sleep at the moment; look for a sleep setting in its firmware (BIOS) or update the graphics driver.'
    }
}

Invoke-Check 'Fast Startup' {
    $sessionPower = 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Power'
    $power = 'HKLM:\SYSTEM\CurrentControlSet\Control\Power'
    $fast = Read-RegistryValue $sessionPower 'HiberbootEnabled'
    $hibernate = Read-RegistryValue $power 'HibernateEnabled'
    if ($null -eq $hibernate) { $hibernate = Read-RegistryValue $power 'HibernateEnabledDefault' }
    if ($null -ne $hibernate -and [int]$hibernate -eq 0) {
        Show-Result 'OK' 'Fast Startup' 'It is not in use.'
    } elseif ($null -eq $fast) {
        Show-Result 'UNKNOWN' 'Fast Startup' 'Windows did not say; if waking after Shut down fails, use Sleep instead.'
    } elseif ([int]$fast -eq 0) {
        Show-Result 'OK' 'Fast Startup' 'It is off.'
    } else {
        Show-Result 'CHECK' 'Fast Startup' 'It is on, and many PCs cannot be woken after Shut down with it, so use Sleep or turn it off in the power button settings.'
    }
}

Invoke-Check 'Going back to sleep after a wake request' {
    # The hidden setting "System unattended sleep timeout", in seconds.
    $group = '238c9fa8-0aad-41ed-83f4-97be242c8f20'
    $setting = '7bc4a2f9-d8fc-4469-b07b-33eb785aaca0'
    $schemes = 'HKLM:\SYSTEM\CurrentControlSet\Control\Power\User\PowerSchemes'
    $title = 'Going back to sleep after a wake request'
    $scheme = [string](Read-RegistryValue $schemes 'ActivePowerScheme')
    $seconds = Read-RegistryValue "HKLM:\SOFTWARE\Policies\Microsoft\Power\PowerSettings\$setting" 'ACSettingIndex'
    if ($null -eq $seconds -and $scheme) {
        $seconds = Read-RegistryValue "$schemes\$scheme\$group\$setting" 'ACSettingIndex'
    }
    if ($null -eq $seconds -and $scheme) {
        $defaults = "HKLM:\SYSTEM\CurrentControlSet\Control\Power\PowerSettings\$group\$setting\DefaultPowerSchemeValues"
        $seconds = Read-RegistryValue "$defaults\$scheme" 'ACSettingIndex'
    }
    if ($null -eq $seconds) {
        Show-Result 'UNKNOWN' $title 'Windows did not say; usually a PC nobody touches sleeps again after 2 minutes, so connect soon after waking it.'
    } elseif ([long]$seconds -eq 0) {
        Show-Result 'OK' $title 'The PC does not go back to sleep early.'
    } elseif ([long]$seconds -lt 300) {
        Show-Result 'CHECK' $title "The PC may sleep again after $(Format-Minutes $seconds) if nobody uses it, so connect soon or raise ""System unattended sleep timeout""."
    } else {
        Show-Result 'OK' $title "The PC stays awake for $(Format-Minutes $seconds) even if nobody uses it."
    }
}

Invoke-Check 'Last wake' {
    # The event's data fields hold a number for the kind of source: 1 power
    # button, 5 device, 6 timer. The device's name is compared, never shown.
    $record = $null
    try {
        $filter = @{ LogName = 'System'; ProviderName = 'Microsoft-Windows-Power-Troubleshooter'; Id = 1 }
        $record = @(Get-WinEvent -FilterHashtable $filter -MaxEvents 1)[0]
    } catch { }
    if ($null -eq $record) {
        Show-Result 'UNKNOWN' 'Last wake' 'Windows has no record of waking from sleep yet; let the PC sleep, wake it with WakeDeck and run this again.'
        return
    }
    $kind = ''
    $source = ''
    foreach ($data in ([xml]$record.ToXml()).Event.EventData.Data) {
        if ($data.Name -eq 'WakeSourceType') { $kind = [string]$data.'#text' }
        if ($data.Name -eq 'WakeSourceText') { $source = Get-PlainName ([string]$data.'#text') }
    }
    $when = $record.TimeCreated.ToString('yyyy-MM-dd HH:mm', $invariant)
    if ($kind -eq '5' -and $source -and $adapterNames -contains $source) {
        Show-Result 'OK' 'Last wake' "On $when a network adapter woke the PC, as a wake request does."
    } elseif ($kind -eq '5') {
        Show-Result 'UNKNOWN' 'Last wake' "On $when a device woke the PC, but not clearly the network adapter; run this again right after waking it with WakeDeck."
    } elseif ($kind -eq '1') {
        Show-Result 'UNKNOWN' 'Last wake' "On $when the power button woke the PC; run this again right after waking it with WakeDeck."
    } elseif ($kind -eq '6') {
        Show-Result 'UNKNOWN' 'Last wake' "On $when a timer woke the PC; run this again right after waking it with WakeDeck."
    } else {
        Show-Result 'UNKNOWN' 'Last wake' "Windows did not record what woke the PC on $when; this is common and no fault by itself."
    }
}

# ---- Sunshine ---------------------------------------------------------------

# Status 4 is running; start type 2 is automatic.
function Show-ServiceState([string]$Title, $Service) {
    $running = [int]$Service.Status -eq 4
    $automatic = [int]$Service.StartType -eq 2
    if ($running -and $automatic) {
        Show-Result 'OK' $Title 'It is running and starts with Windows.'
    } elseif ($running) {
        Show-Result 'CHECK' $Title 'It is running but does not start with Windows; set its startup type to Automatic in the Services app.'
    } elseif ($automatic) {
        Show-Result 'CHECK' $Title 'It is not running although it should start with Windows; restart it in the Services app.'
    } else {
        Show-Result 'CHECK' $Title 'It is not running; in the Services app, start it and set its startup type to Automatic.'
    }
}

Invoke-Check 'Sunshine' {
    $service = @(Get-Service -Name 'SunshineService' -ErrorAction SilentlyContinue)
    if ($service.Count -gt 0) {
        Show-ServiceState 'Sunshine service' $service[0]
    } elseif (@(Get-Process -Name 'sunshine' -ErrorAction SilentlyContinue).Count -gt 0) {
        Show-Result 'CHECK' 'Sunshine service' 'Sunshine runs as a normal program, so it is missing until someone signs in; install it as a service.'
    } else {
        Show-Result 'CHECK' 'Sunshine service' 'Sunshine was not found as a service; install it, or ignore this if you stream with something else.'
    }
}

# ---- Tailscale --------------------------------------------------------------

Invoke-Check 'Tailscale' {
    $service = @(Get-Service -Name 'Tailscale' -ErrorAction SilentlyContinue)
    if ($service.Count -eq 0) {
        Show-Result 'UNKNOWN' 'Tailscale service' 'Tailscale is not installed here; you only need it if you use it to play from outside your home.'
        return
    }
    Show-ServiceState 'Tailscale service' $service[0]

    $programs = $env:ProgramW6432
    if (-not $programs) { $programs = $env:ProgramFiles }
    $tool = Join-Path $programs 'Tailscale\tailscale.exe'

    # Only a few answers are taken from the tool; its text is never shown.
    $status = $null
    $statusText = Read-ToolText $tool 'status --json --peers=false' -Utf8
    if ($statusText) { try { $status = $statusText | ConvertFrom-Json } catch { } }
    if ($null -eq $status -or -not $status.BackendState) {
        Show-Result 'UNKNOWN' 'Tailscale connection' 'Its tool gave no answer; look at the Tailscale icon near the clock.'
    } elseif ($status.BackendState -ne 'Running') {
        Show-Result 'CHECK' 'Tailscale connection' 'Tailscale is not connected; open it and sign in or connect.'
    } else {
        Show-Result 'OK' 'Tailscale connection' 'Tailscale is connected.'
        $expiry = $null
        if ($status.Self) { $expiry = $status.Self.KeyExpiry }
        if (-not $status.Self) {
            Show-Result 'UNKNOWN' 'Tailscale login' 'Its tool did not say when the login of this PC ends.'
        } elseif (-not $expiry) {
            Show-Result 'OK' 'Tailscale login' 'Its tool shows no end date for the login of this PC.'
        } else {
            # Newer PowerShell turns the text into a date by itself.
            if ($expiry -isnot [datetime]) {
                $expiry = [DateTimeOffset]::Parse(([string]$expiry -replace '\.\d+', ''), $invariant).UtcDateTime
            }
            $days = [math]::Floor(($expiry.ToUniversalTime() - [datetime]::UtcNow).TotalDays)
            if ($days -lt 0) {
                Show-Result 'CHECK' 'Tailscale login' 'The login of this PC has expired; sign in again in Tailscale.'
            } elseif ($days -lt 45) {
                Show-Result 'CHECK' 'Tailscale login' "Days until the login of this PC ends: $days; sign in again before you travel, or turn off key expiry for it."
            } else {
                Show-Result 'OK' 'Tailscale login' "The login of this PC is valid for $days more days."
            }
        }
    }

    $prefs = $null
    $prefsText = Read-ToolText $tool 'debug prefs' -Utf8
    if ($prefsText) { try { $prefs = $prefsText | ConvertFrom-Json } catch { } }
    # The value is left out when it is off, so another one shows that the answer is complete.
    if ($null -eq $prefs -or -not ($prefs.PSObject.Properties.Name -contains 'WantRunning')) {
        Show-Result 'UNKNOWN' 'Tailscale unattended mode' 'Its tool did not say; look for "Run unattended" in the preferences of the Tailscale icon.'
    } elseif ($prefs.ForceDaemon) {
        Show-Result 'OK' 'Tailscale unattended mode' 'It is on, so the PC can be reached before anyone signs in.'
    } else {
        Show-Result 'CHECK' 'Tailscale unattended mode' 'It is off; turn on "Run unattended" in the preferences of the Tailscale icon, so the PC can be reached before anyone signs in.'
    }
}

# ---- Power ------------------------------------------------------------------

Invoke-Check 'Power' {
    Add-Type -AssemblyName System.Windows.Forms
    # 0: on battery, 1: plugged in, 255: Windows does not know.
    $supply = [int][System.Windows.Forms.SystemInformation]::PowerStatus.PowerLineStatus
    if ($supply -eq 1) {
        Show-Result 'OK' 'Power' 'The PC is plugged in.'
    } elseif ($supply -eq 0) {
        Show-Result 'CHECK' 'Power' 'The PC runs on battery, and many laptops cannot be woken that way, so plug it in.'
    } else {
        Show-Result 'UNKNOWN' 'Power' 'Windows did not say whether the PC is plugged in.'
    }
}

''
'One thing this script cannot see: Wake-on-LAN must also be on in the PC''s firmware (BIOS).'
'The real test is to put the PC to sleep and wake it with WakeDeck.'
