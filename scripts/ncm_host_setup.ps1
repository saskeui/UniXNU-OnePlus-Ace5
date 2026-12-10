<#
.SYNOPSIS
  Configure Windows 10/11 USB CDC-NCM adapter ("Giulia Lab Ace 5 XNU Debug")
  for 480 Mbps Ethernet networking with OnePlus Ace 5 UniXNU (`en1`).
.EXAMPLE
  .\scripts\ncm_host_setup.ps1 -TriggerProbe -PingCount 10
#>
[CmdletBinding()]
param(
    [string]$HostIp = '10.77.0.1',
    [int]$PrefixLength = 24,
    [string]$DeviceIp = '10.77.0.2',
    [string]$HostMac = '02-47-49-55-4C-02',
    [string]$ComPort = 'AUTO',
    [int]$PingCount = 6,
    [switch]$TriggerProbe,
    [switch]$SkipIpConfig
)

$ErrorActionPreference = 'Stop'

function Find-Ace5NcmAdapter {
    $adapters = @(Get-NetAdapter -ErrorAction SilentlyContinue)
    $match = $adapters | Where-Object { $_.MacAddress -eq $HostMac } | Select-Object -First 1
    if (-not $match) {
        $match = $adapters | Where-Object { $_.InterfaceDescription -like '*Giulia Lab*' } | Select-Object -First 1
    }
    return $match
}

function Find-Ace5ComPort {
    $devs = @(Get-CimInstance Win32_PnPEntity -ErrorAction SilentlyContinue |
        Where-Object { $_.PNPDeviceID -like 'USB\VID_1209&PID_0002*' -and $_.Name -match '\((COM\d+)\)' })
    if ($devs.Count -gt 0 -and $devs[0].Name -match '\((COM\d+)\)') {
        return $Matches[1]
    }
    return $null
}

function Send-ComCommands {
    param([string]$PortName, [string[]]$Commands)
    $sp = New-Object System.IO.Ports.SerialPort $PortName, 115200, 'None', 8, 'One'
    $sp.ReadTimeout = 300
    $sp.WriteTimeout = 1000
    $sp.DtrEnable = $true
    $sp.Open()
    try {
        Start-Sleep -Milliseconds 150
        $sp.DiscardInBuffer()
        foreach ($cmd in $Commands) {
            $sp.Write("$cmd`n")
            Start-Sleep -Milliseconds 350
            try {
                $resp = $sp.ReadExisting()
                foreach ($line in ($resp -split "`r?`n")) {
                    if ($line -match 'GIULIA NCM') {
                        Write-Host "  [COM] $line"
                    }
                }
            } catch {}
        }
    } finally {
        $sp.Close()
        $sp.Dispose()
    }
}

$nic = Find-Ace5NcmAdapter
if (-not $nic) {
    Write-Error "Ace 5 USB CDC-NCM adapter (MAC $HostMac) not found. Ensure boot-args contain vermeer_usb=1 giulia_usb_ncm=1."
    exit 1
}

Write-Host "=== Ace 5 USB CDC-NCM Adapter ==="
Write-Host ("  Name        : {0}" -f $nic.Name)
Write-Host ("  Description : {0}" -f $nic.InterfaceDescription)
Write-Host ("  Status      : {0}" -f $nic.Status)
Write-Host ("  LinkSpeed   : {0}" -f $nic.LinkSpeed)
Write-Host ("  MacAddress  : {0}" -f $nic.MacAddress)
Write-Host ("  IfIndex     : {0}" -f $nic.ifIndex)

if ($nic.LinkSpeed -eq '0 bps') {
    Write-Warning "LinkSpeed is 0 bps; verify kernel includes Wave 8G CONNECTION_SPEED_CHANGE-before-NETWORK_CONNECTION ordering."
}

if (-not $SkipIpConfig) {
    Write-Host "Configuring $HostIp/$PrefixLength on $($nic.Name)..."
    Get-NetIPAddress -InterfaceIndex $nic.ifIndex -AddressFamily IPv4 -ErrorAction SilentlyContinue |
        Remove-NetIPAddress -Confirm:$false -ErrorAction SilentlyContinue
    New-NetIPAddress -InterfaceIndex $nic.ifIndex -IPAddress $HostIp -PrefixLength $PrefixLength -PolicyStore ActiveStore | Out-Null
    Write-Host "  IPv4 configured: $HostIp/$PrefixLength"
}

if ($TriggerProbe) {
    $port = if ($ComPort -eq 'AUTO') { Find-Ace5ComPort } else { $ComPort }
    if ($port) {
        Write-Host "Triggering kernel responder + NTB TX probe on $port..."
        Send-ComCommands -PortName $port -Commands @(
            "usb.ncm.ipv4 $DeviceIp",
            'usb.ncm.txtest 4',
            'usb.ncm.status'
        )
    } else {
        Write-Warning "Companion COM port (VID_1209&PID_0002) not found; skipping COM trigger."
    }
}

if ($PingCount -gt 0) {
    Write-Host "=== Bidirectional ICMPv4 Verification ($DeviceIp, 64 B & 1400 B) ==="
    foreach ($sz in @(64, 1400)) {
        Write-Host ("--- ping -n {0} -l {1} {2} ---" -f $PingCount, $sz, $DeviceIp)
        & ping.exe -n $PingCount -l $sz -w 1000 $DeviceIp
    }
}

$stats = Get-NetAdapterStatistics -Name $nic.Name -ErrorAction SilentlyContinue
if ($stats) {
    Write-Host "=== Host Adapter Statistics ==="
    Write-Host ("  SentBytes={0} SentUnicastPackets={1} ReceivedBytes={2} ReceivedUnicastPackets={3}" -f `
        $stats.SentBytes, $stats.SentUnicastPackets, $stats.ReceivedBytes, $stats.ReceivedUnicastPackets)
}
