# Records OneCart's USB serial console (the kernel's g_serial gadget, 0525:a4a7) to a file: waits for the port to appear, reads until it goes
# away or the time is up.
#   powershell -File tools/serial.ps1 out/serial.log [seconds]
param([string]$Out = "out/serial.log", [int]$Seconds = 240)
$deadline = (Get-Date).AddSeconds($Seconds)
Set-Content -Path $Out -Value "" -Encoding ascii
function Find-Port {
    Get-CimInstance Win32_PnPEntity -Filter "PNPDeviceID LIKE 'USB\\VID_0525&PID_A4A7%'" -ErrorAction SilentlyContinue |
        ForEach-Object { if ($_.Name -match '\((COM\d+)\)') { $Matches[1] } } | Select-Object -First 1
}
while ((Get-Date) -lt $deadline) {
    $port = Find-Port
    if (-not $port) { Start-Sleep -Milliseconds 300; continue }
    Add-Content -Path $Out -Value "== $(Get-Date -Format HH:mm:ss) $port appeared"
    try {
        $sp = New-Object System.IO.Ports.SerialPort $port, 115200
        $sp.ReadTimeout = 500
        $sp.DtrEnable = $true
        $sp.Open()
        while ((Get-Date) -lt $deadline) {
            try { $line = $sp.ReadLine(); Add-Content -Path $Out -Value $line.TrimEnd() }
            catch [System.TimeoutException] { if (-not (Find-Port)) { break } }
        }
        $sp.Close()
    } catch { Add-Content -Path $Out -Value "== $(Get-Date -Format HH:mm:ss) ${port}: $($_.Exception.Message)" }
    Start-Sleep -Milliseconds 300
}
Add-Content -Path $Out -Value "== $(Get-Date -Format HH:mm:ss) done"
