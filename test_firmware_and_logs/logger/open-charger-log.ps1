param(
    [string]$Port = 'COM8',
    [string]$LogPath
)

$portText = $Port.Trim().ToUpperInvariant()
if ($portText -match '^[0-9]+$') {
    $portName = "COM$portText"
} elseif ($portText -match '^(?:\\\\\.\\)?COM([0-9]+)$') {
    # SerialPort expects COM10, even if the caller used the Win32 \\.\COM10 form.
    $portName = "COM$($Matches[1])"
} else {
    throw "Vigane pordi nimi '$Port'. Kasuta näiteks COM10 või 10."
}

$Host.UI.RawUI.WindowTitle = "Robotont charger log - $portName 19200"
$logDirectory = Join-Path (Split-Path -Parent $PSScriptRoot) 'logs'
if ([string]::IsNullOrWhiteSpace($LogPath)) {
    New-Item -ItemType Directory -Force -Path $logDirectory | Out-Null
    $LogPath = Join-Path $logDirectory ("charger-{0}-{1}.log" -f $portName, (Get-Date -Format 'yyyyMMdd-HHmmss'))
} else {
    $LogPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($LogPath)
    $parent = Split-Path -Parent $LogPath
    if ($parent) { New-Item -ItemType Directory -Force -Path $parent | Out-Null }
}

Write-Host 'Robotont charger serial log' -ForegroundColor Cyan
Write-Host "$portName, 19200 baud. Sulgemiseks vajuta Ctrl+C." -ForegroundColor DarkGray
Write-Host "Logifail: $LogPath" -ForegroundColor Green
Write-Host ''

$serial = [System.IO.Ports.SerialPort]::new($portName, 19200, 'None', 8, 'One')
$serial.ReadTimeout = 2000
$serial.DtrEnable = $false
$serial.RtsEnable = $false
$writer = $null
$started = Get-Date

try {
    for ($attempt = 1; $attempt -le 5; $attempt++) {
        try {
            $serial.Open()
            break
        } catch [System.IO.IOException] {
            if ($attempt -eq 5) { throw }
            Write-Warning "Porti $portName ei saanud veel avada ($($_.Exception.Message)). Proovin uuesti..."
            Start-Sleep -Seconds 1
        }
    }
    $writer = [System.IO.StreamWriter]::new($LogPath, $false, [System.Text.UTF8Encoding]::new($false))
    $writer.AutoFlush = $true
    $writer.WriteLine("# Robotont charger log; port=$portName; baud=19200; started=$($started.ToString('yyyy-MM-dd HH:mm:ss zzz'))")
    Start-Sleep -Milliseconds 100
    $serial.Write('~')
    while ($true) {
        try {
            $payload = $serial.ReadLine().TrimEnd("`r", "`n")
            $now = Get-Date
            $line = '[{0}] {1}' -f $now.ToString('yyyy-MM-dd HH:mm:ss'), $payload
            Write-Host $line
            $writer.WriteLine($line)
        } catch [System.TimeoutException] {
            # Keep the window responsive while the target is quiet.
        }
    }
} catch [System.UnauthorizedAccessException] {
    Write-Error "$portName on juba teise programmi kasutuses või ligipääs on keelatud. Windows: $($_.Exception.Message)"
} catch [System.IO.IOException] {
    $available = ([System.IO.Ports.SerialPort]::GetPortNames() | Sort-Object) -join ', '
    Write-Error "Porti $portName ei saanud viie katsega avada. Windows: $($_.Exception.Message) Arvutis leitud pordid: $available"
} catch [System.ArgumentException] {
    $available = ([System.IO.Ports.SerialPort]::GetPortNames() | Sort-Object) -join ', '
    Write-Error "Porti $portName ei saanud kasutada. Windows: $($_.Exception.Message) Arvutis leitud pordid: $available"
} finally {
    if ($serial.IsOpen) { $serial.Close() }
    if ($null -ne $writer) {
        $writer.WriteLine("# stopped=$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss zzz')")
        $writer.Dispose()
    }
}
