# Makes the setup, the nosetup zip and the portable zip from one built LedBridgeClient.exe.
param(
    [Parameter(Mandatory)] [ValidateSet("x64", "x86", "arm64")] [string] $Arch,
    [Parameter(Mandatory)] [string] $Exe,
    [Parameter(Mandatory)] [string] $Output,
    # ISCC.exe of Inno Setup. Without it only the zips are made.
    [string] $Iscc
)
$ErrorActionPreference = "Stop"

function Read-Messages([string] $File) {
    $section = ""
    $all = @{}
    foreach ($line in Get-Content -Encoding UTF8 $File) {
        if ($line -match '^\s*\[(\w+)\]') { $section = $Matches[1] }
        elseif ($section -in "Messages", "CustomMessages" -and $line -match '^(\w+)=(.*)$') {
            $all["$section.$($Matches[1])"] = $Matches[2]
        }
    }
    $all
}
function Get-Placeholders([string] $Text) {
    ([regex]::Matches($Text, '%\d|\[\w+(/\w+)?\]') | ForEach-Object Value | Sort-Object -Unique) -join " "
}

$version = (Get-Item $Exe).VersionInfo.ProductVersion
$work = Join-Path ([IO.Path]::GetTempPath()) "LedBridge-$Arch-$PID"
$program = Join-Path $work "LED Bridge Client"
New-Item -ItemType Directory -Force "$program\licenses", $Output | Out-Null
try {
    $Output = (Resolve-Path $Output).Path
    Copy-Item $Exe "$program\LedBridgeClient.exe"
    Copy-Item "$PSScriptRoot\README.txt" $program
    Copy-Item "$PSScriptRoot\..\..\licenses\*", "$PSScriptRoot\licenses\*" "$program\licenses"
    $name = "LedBridge-$version-windows-$Arch"

    if ($Iscc) {
        $english = Read-Messages (Join-Path (Split-Path $Iscc) "Default.isl")
        $romanian = Read-Messages "$PSScriptRoot\Romanian.isl"
        $wrong = $english.Keys | Sort-Object | Where-Object {
            -not $romanian.ContainsKey($_) -or
            (Get-Placeholders $english[$_]) -ne (Get-Placeholders $romanian[$_])
        } | ForEach-Object { "$_=$($english[$_])" }
        # A newer Inno Setup may add messages. They appear in English until they are translated.
        $prefix = if ($env:GITHUB_ACTIONS) { "::warning::" } else { "WARNING: " }
        $wrong | ForEach-Object { "${prefix}Romanian.isl is outdated: $_" }

        & $Iscc /Qp "/DArch=$Arch" "/DVersion=$version" "/DSource=$program" "/DOutput=$Output" "$PSScriptRoot\LedBridgeClient.iss"
        if ($LASTEXITCODE) { throw "Inno Setup failed with exit code $LASTEXITCODE" }
    }
    Compress-Archive $program "$Output\$name-nosetup.zip" -Force
    Set-Content -Encoding ascii "$program\portable.txt" "Settings are kept in the data folder next to this file."
    Compress-Archive $program "$Output\$name-portable.zip" -Force
} finally {
    Remove-Item -Recurse -Force $work
}
Get-ChildItem $Output -Filter "$name*" | Select-Object Name, Length
