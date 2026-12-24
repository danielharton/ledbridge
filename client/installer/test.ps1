# Installs, starts and removes the packages made by package.ps1. The setup and the nosetup zip use
# the real AppData folder of the current user, so they are only tested on throwaway CI machines.
param(
    [Parameter(Mandatory)] [ValidateSet("x64", "x86", "arm64")] [string] $Arch,
    [Parameter(Mandatory)] [string] $Packages
)
$ErrorActionPreference = "Stop"
$data = "$env:LOCALAPPDATA\LedBridgeClient"
$work = Join-Path ([IO.Path]::GetTempPath()) "LedBridge-test-$PID"

function Get-Package([string] $Kind) {
    $found = @(Get-ChildItem $Packages -Filter "LedBridge-*-windows-$Arch-$Kind")
    if ($found.Count -ne 1) { throw "Expected one $Kind for $Arch, found $($found.Count)" }
    $found[0].FullName
}
function Assert-Starts([string] $Exe, [string] $Settings) {
    $machine = [BitConverter]::ToUInt16([IO.File]::ReadAllBytes($Exe), [BitConverter]::ToInt32([IO.File]::ReadAllBytes($Exe), 60) + 4)
    $expected = @{ x64 = 0x8664; x86 = 0x14c; arm64 = 0xaa64 }[$Arch]
    if ($machine -ne $expected) { throw "$Exe is not built for $Arch" }
    $process = Start-Process $Exe -PassThru
    try {
        for ($i = 0; $i -lt 30 -and -not $process.HasExited; $i++) {
            Start-Sleep -Milliseconds 500
            $process.Refresh()
            if ($process.MainWindowHandle -ne 0 -and (Test-Path $Settings)) { break }
        }
        Start-Sleep 2
        if ($process.HasExited) { throw "$Exe ended with exit code $($process.ExitCode)" }
        if ($process.MainWindowHandle -eq 0) { throw "$Exe shows no window" }
        if (-not (Test-Path $Settings)) { throw "$Exe did not create $Settings" }
        "started: '$($process.MainWindowTitle)', settings in $Settings"
    } finally {
        if (-not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
    }
}

try {
    Expand-Archive (Get-Package "portable.zip") "$work\portable"
    $app = "$work\portable\LED Bridge Client"
    Assert-Starts "$app\LedBridgeClient.exe" "$app\data\settings.json"

    if (-not $env:CI) {
        "Not on CI: the setup and the nosetup zip were not tested."
        return
    }
    if (Test-Path $data) { throw "The portable version wrote to $data" }

    Expand-Archive (Get-Package "nosetup.zip") "$work\nosetup"
    Assert-Starts "$work\nosetup\LED Bridge Client\LedBridgeClient.exe" "$data\settings.json"
    if (Test-Path "$work\nosetup\LED Bridge Client\data") { throw "The nosetup version is portable" }

    foreach ($language in "en", "ro") {
        Remove-Item -Recurse -Force $data
        $folder = "$work\installed-$language"
        $setup = Start-Process (Get-Package "setup.exe") -Wait -PassThru -ArgumentList "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/CURRENTUSER", "/LANG=$language", "/DIR=`"$folder`"", "/LOG=`"$work\setup-$language.log`""
        if ($setup.ExitCode) { Get-Content "$work\setup-$language.log"; throw "Setup failed: $($setup.ExitCode)" }
        $shortcut = Join-Path ([Environment]::GetFolderPath("Programs")) "LED Bridge Client.lnk"
        if (-not (Test-Path $shortcut)) { throw "Setup made no Start menu shortcut" }
        Assert-Starts "$folder\LedBridgeClient.exe" "$data\settings.json"

        Start-Process "$folder\unins000.exe" -Wait -ArgumentList "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART"
        for ($i = 0; $i -lt 20 -and (Test-Path "$folder\LedBridgeClient.exe"); $i++) { Start-Sleep -Milliseconds 500 }
        if ((Test-Path "$folder\LedBridgeClient.exe") -or (Test-Path $shortcut)) { throw "Uninstall left the program behind" }
        if (-not (Test-Path "$data\settings.json")) { throw "Uninstall deleted the user's settings" }
        "installed and removed: $language"
    }
} finally {
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
