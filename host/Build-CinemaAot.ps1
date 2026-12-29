[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$FlutterProject,
    [Parameter(Mandatory)][string]$FlutterSdk,
    [Parameter(Mandatory)][string]$PubCache,
    [Parameter(Mandatory)][string]$AppData,
    [Parameter(Mandatory)][string]$AndroidSdk,
    [Parameter(Mandatory)][string]$Ndk,
    [Parameter(Mandatory)][string]$Output
)
$ErrorActionPreference = 'Stop'
$sdk = (Resolve-Path -LiteralPath $FlutterSdk).Path
$flutter = Join-Path $sdk 'bin/flutter.bat'
$inputPatch = Join-Path $PSScriptRoot 'dreampro-flutter-text-input.patch'
$out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
$env:APPDATA = $env:LOCALAPPDATA = (Resolve-Path -LiteralPath $AppData).Path
$env:PUB_CACHE = (Resolve-Path -LiteralPath $PubCache).Path
$env:ANDROID_HOME = (Resolve-Path -LiteralPath $AndroidSdk).Path
$env:ANDROID_NDK_HOME = (Resolve-Path -LiteralPath $Ndk).Path
$env:CI = 'true'
Push-Location -LiteralPath $FlutterProject
$patched = $false
try {
    & git -C $sdk -c core.whitespace=cr-at-eol apply $inputPatch
    if ($LASTEXITCODE -ne 0) { throw 'Dream Pro Flutter text input patch failed.' }
    $patched = $true
    $defs = Get-Content -LiteralPath 'pili_release.json' -Raw -Encoding UTF8 | ConvertFrom-Json -AsHashtable
    $defs['DREAMPRO_CINEMA'] = 'true'
    $encoded = ($defs.GetEnumerator() | ForEach-Object {
        [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes("$($_.Key)=$($_.Value)"))
    }) -join ','
    & $flutter --no-version-check pub get --offline
    if ($LASTEXITCODE -ne 0) { throw 'Offline pub resolution failed.' }
    # The pinned SDK's low-level assemble command expects one encoded Dart define list.
    & $flutter --no-version-check assemble "--output=$out" '-dBuildMode=release' '-dTargetPlatform=android-arm64' `
        '-dAndroidArchs=arm64-v8a' "--dart-define=$encoded" android_aot_bundle_release_android-arm64
    if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath (Join-Path $out 'arm64-v8a/app.so'))) {
        throw 'Release ARM64 AOT build failed.'
    }
} finally {
    Pop-Location
    if ($patched) {
        & git -C $sdk -c core.whitespace=cr-at-eol apply --reverse $inputPatch
        if ($LASTEXITCODE -ne 0) { throw 'Failed to restore Flutter SDK text input.' }
    }
}
