# Compile-time only. Generate matching NSIS File/Delete instructions from one inventory.
param([Parameter(Mandatory)][string]$Stage, [Parameter(Mandatory)][string]$Output)
$ErrorActionPreference = 'Stop'
$root = (Get-Item -LiteralPath $Stage).FullName.TrimEnd('\')
$required = @('BusterVPN.exe','buster-app.exe','buster-service.exe','buster-updater.exe',
    'busterctl.exe','buster_ffi.dll','resources.pri','Microsoft.ui.xaml.dll',
    'Microsoft.WindowsAppRuntime.dll','cores\sing-box.exe','cores\xray.exe',
    'cores\wintun.dll','cores\geoip-ru.srs','cores\geosite-ru.srs','cores\geosite-category-ads-all.srs')
foreach ($name in $required) {
    if ((Get-Item -LiteralPath (Join-Path $root $name)).Length -le 0) { throw "Empty package file $name" }
}
$files = @(Get-ChildItem -LiteralPath $root -File -Recurse | Where-Object {
    $_.Extension -notin '.pdb','.lib','.exp','.winmd','.iobj','.ipdb','.log','.tmp','.bak' -and
    $_.Name -notin 'profiles.dat','settings.json','subscriptions.dat','Uninstall.exe'
} | ForEach-Object {
    $relative = $_.FullName.Substring($root.Length + 1)
    if ($relative -match '[$"]') { throw "Unsupported NSIS filename $relative" }
    if ($relative -ne 'xray.exe') { $relative }
} | Sort-Object)
$dirs = @{}
$lines = @(
    '!macro InstallPayload'
    foreach ($file in $files) {
        $dir = [IO.Path]::GetDirectoryName($file)
        '  SetOutPath "$INSTDIR\' + $dir + '"'
        '  File "${STAGE_DIR}\' + $file + '"'
        while ($dir) {
            $dirs[$dir] = $true
            $dir = [IO.Path]::GetDirectoryName($dir)
        }
    }
    '!macroend'
    '!macro RemovePayload base'
    foreach ($file in $files) { '  Delete "${base}\' + $file + '"' }
    foreach ($dir in ($dirs.Keys | Sort-Object -Descending)) { '  RMDir "${base}\' + $dir + '"' }
    '!macroend'
)
[IO.File]::WriteAllLines($Output, [string[]]$lines, [Text.UTF8Encoding]::new($true))
