# Embedded by NSIS. Exit nonzero on any incomplete service transition.
param([ValidateSet('Stop','Register','Uninstall')][string]$Action, [string]$InstallDir, [string]$PreviousDir)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.ServiceProcess
$name = 'BusterVPNService'
function Find-BusterService {
    [ServiceProcess.ServiceController]::GetServices() | Where-Object ServiceName -eq $name
}
function Wait-BusterState($Service, [ServiceProcess.ServiceControllerStatus]$State, $Seconds) {
    $Service.WaitForStatus($State, [TimeSpan]::FromSeconds($Seconds))
    $Service.Refresh()
    if ($Service.Status -ne $State) { throw "$name failed to reach $State" }
}
try {
    $svc = Find-BusterService
    if ($Action -eq 'Register') {
        $exe = Join-Path $InstallDir 'buster-service.exe'
        if (!(Test-Path -LiteralPath $exe -PathType Leaf)) { throw "Missing $exe" }
        $command = '"' + $exe + '"'
        if ($svc) {
            $instance = Get-CimInstance Win32_Service -Filter "Name='$name'"
            $config = Invoke-CimMethod -InputObject $instance -MethodName Change -Arguments @{
                PathName = $command
                StartMode = 'Automatic'
            }
            if ($config.ReturnValue -ne 0) { throw "Service configuration failed ($($config.ReturnValue))" }
        } else {
            New-Service -Name $name -DisplayName 'BusterVPN Background Service' -BinaryPathName $command -StartupType Automatic | Out-Null
        }
        $svc = Find-BusterService
        $registered = Get-ItemPropertyValue -LiteralPath "HKLM:\SYSTEM\CurrentControlSet\Services\$name" -Name ImagePath
        if (!$svc -or $registered -ne $command) { throw "$name registration check failed" }
        $svc.Start()
        Wait-BusterState $svc Running 15
        exit 0
    }

    $roots = @($InstallDir, $PreviousDir, "$env:LOCALAPPDATA\Programs\BusterVPN",
        "$env:LOCALAPPDATA\BusterVPN", "$env:ProgramW6432\BusterVPN", "$env:ProgramFiles\BusterVPN")
    $paths = foreach ($root in $roots) {
        if (!$root -or ![IO.Path]::IsPathRooted($root)) { continue }
        foreach ($app in 'BusterVPN.exe','buster-app.exe','BusterVPN.WinUI.exe') {
            [IO.Path]::Combine($root,$app)
        }
    }
    $clients = @(Get-Process -Name BusterVPN,buster-app,BusterVPN.WinUI -ErrorAction SilentlyContinue |
        Where-Object { $_.Path -in $paths })
    foreach ($client in $clients) { [void]$client.CloseMainWindow() }
    $clock = [Diagnostics.Stopwatch]::StartNew()
    foreach ($client in $clients) {
        $remaining = [Math]::Max(0, 10000 - [int]$clock.ElapsedMilliseconds)
        [void]$client.WaitForExit($remaining)
    }
    if ($svc) {
        if ($svc.Status -eq 'StartPending') { Wait-BusterState $svc Running 10 }
        if ($svc.Status -notin 'Stopped','StopPending') { $svc.Stop() }
        Wait-BusterState $svc Stopped 20
    }
    foreach ($client in $clients) {
        if (!$client.HasExited) {
            $client.Kill()
            if (!$client.WaitForExit(5000)) { throw "Client still running ($($client.Id))" }
        }
    }
    if ($Action -eq 'Uninstall' -and $svc) {
        $svc.Dispose()
        & "$env:SystemRoot\System32\sc.exe" delete $name
        if ($LASTEXITCODE -ne 0) { throw "Service deletion failed ($LASTEXITCODE)" }
    }
} catch {
    Write-Output $_.Exception.Message
    exit 1
}
