# Installs the newest stable Inno Setup into the given folder.
param(
    [Parameter(Mandatory)] [string] $Folder,
    # Only says which file would be installed.
    [switch] $FindOnly
)
$ErrorActionPreference = "Stop"

$headers = @{}
if ($env:GITHUB_TOKEN) { $headers.Authorization = "Bearer $env:GITHUB_TOKEN" }
$releases = Invoke-RestMethod "https://api.github.com/repos/jrsoftware/issrc/releases?per_page=100" -Headers $headers
# Some betas are not marked as pre-releases, and updates of old versions can be the most recent
# release, so the version in the file name decides.
$asset = $releases | Where-Object { -not $_.prerelease -and -not $_.draft } | ForEach-Object { $_.assets } |
    Where-Object { $_.name -match '^innosetup-\d+(\.\d+)+(-x64)?\.exe$' } |
    Sort-Object { [version] ($_.name -replace '^innosetup-|(-x64)?\.exe$') }, { $_.name -like "*-x64.exe" } -Descending |
    Select-Object -First 1
if (-not $asset) { throw "No stable Inno Setup release was found" }
"Newest stable release: $($asset.browser_download_url)"
if ($FindOnly) { return }

$setup = Join-Path ([IO.Path]::GetTempPath()) $asset.name
Invoke-WebRequest $asset.browser_download_url -OutFile $setup -UseBasicParsing
$signature = Get-AuthenticodeSignature $setup
if ($signature.Status -ne "Valid") { throw "The download has no valid signature: $($signature.Status)" }
$process = Start-Process $setup -Wait -PassThru -ArgumentList "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/CURRENTUSER", "/DIR=`"$Folder`""
if ($process.ExitCode) { throw "Inno Setup could not be installed: $($process.ExitCode)" }
if (-not (Test-Path "$Folder\ISCC.exe")) { throw "Inno Setup has no ISCC.exe in $Folder" }
