[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Distribution,
    [Parameter(Mandatory)][string]$R15Apk,
    [Parameter(Mandatory)][string]$Ndk,
    [Parameter(Mandatory)][string]$BuildTools,
    [Parameter(Mandatory)][string]$AndroidJar,
    [Parameter(Mandatory)][string]$JavaExe,
    [Parameter(Mandatory)][string]$PythonExe,
    [Parameter(Mandatory)][string]$WorkParent,
    [Parameter(Mandatory)][string]$Keystore,
    [Parameter(Mandatory)][string]$OutApk,
    [string]$FlutterAot
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false

function Run([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "Tool failed ($LASTEXITCODE): $Exe" }
}
function Pin([string]$Path, [string]$Sha) {
    if ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $Sha) { throw "Input hash mismatch: $Path" }
}

$dist = (Resolve-Path -LiteralPath $Distribution).Path
$r15 = (Resolve-Path -LiteralPath $R15Apk).Path
$ndkBin = Join-Path (Resolve-Path -LiteralPath $Ndk).Path 'toolchains/llvm/prebuilt/windows-x86_64/bin'
$bt = (Resolve-Path -LiteralPath $BuildTools).Path
$jar = (Resolve-Path -LiteralPath $AndroidJar).Path
$java = (Resolve-Path -LiteralPath $JavaExe).Path
$javac = Join-Path (Split-Path -Parent $java) 'javac.exe'
$py = (Resolve-Path -LiteralPath $PythonExe).Path
$key = (Resolve-Path -LiteralPath $Keystore).Path
$src = Join-Path $dist 'Source'
$stock = Join-Path $dist 'PiliPlus_VR_Quest3_TURBO_DepthView.apk'
$manifest = Join-Path $PSScriptRoot 'r15-manifest.xml'
$overlay = Join-Path $PSScriptRoot 'package_probe.py'
$out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutApk)
$flutterArgs = @()
if ($FlutterAot) { $flutterArgs += (Resolve-Path -LiteralPath $FlutterAot).Path }
if (-not $env:PILI_DREAMPRO_KS_PASS) { throw 'Set PILI_DREAMPRO_KS_PASS for the existing local key.' }
if (Test-Path -LiteralPath $out) { throw 'Choose a new APK output file.' }
if ($out -match '[^\x20-\x7e]') { throw 'Choose an ASCII output path for Windows aapt.' }
Pin $stock 'A313F70AF6DE0AEA2F6BF969F6F08F8ED4CD91E8A5DC3A949C2F0D9FA458A604'
Pin $r15 'D2FD419501011BBAF5E4227C320502D14D235A857292CBDCD31D04C5BE9CCA54'
Pin $manifest '077FED639DA34D08074AE635A9325933646EC253AEA7C11545A4EFCDDA52CD47'
$sums = Join-Path $src 'Source_SHA256SUMS.txt'
Pin $sums 'E67C14AFF3AFA8EC6A2CFB5E7A3CEE9052EA765BEE44F1C7DD58FA593B9F7216'
$lines = @(Get-Content -LiteralPath $sums -Encoding UTF8)
if ($lines.Count -ne 5113) { throw 'Unexpected source manifest line count.' }
foreach ($line in $lines) {
    if ($line -notmatch '^([0-9a-f]{64})  (.+)$') { throw 'Unexpected source manifest syntax.' }
    Pin (Join-Path $src $Matches[2]) $Matches[1]
}
Write-Output "Pinned APK and r15 verified; $($lines.Count) source hashes matched."

$work = (New-Item -ItemType Directory -Path (Join-Path $WorkParent ('r39-build-' + [Guid]::NewGuid().ToString('N')))).FullName
if ($work -match '[^\x20-\x7e]') { throw 'Choose an ASCII scratch path for Windows aapt.' }
Write-Output "Scratch: $work"
$hostClasses = (New-Item -ItemType Directory -Path (Join-Path $work 'host-classes')).FullName
Run $javac @('--release','8','-d',$hostClasses,(Join-Path $PSScriptRoot 'BrowserHandoff.java'),
    (Join-Path $PSScriptRoot 'tests/BrowserHandoffTest.java'))
Run $java @('-cp',$hostClasses,'com.example.piliplus.browserprobe.BrowserHandoffTest')
$frames = Join-Path $work 'framework'
$apktool = Join-Path $work 'apktool.jar'
Copy-Item -Recurse -LiteralPath (Join-Path $src 'tools/framework') -Destination $frames
Copy-Item -LiteralPath (Join-Path $src 'tools/apktool.jar') -Destination $apktool
$localStock = Join-Path $work 'stock.apk'
$localBase = Join-Path $work 'r15.apk'
Copy-Item -LiteralPath $stock -Destination $localStock
Copy-Item -LiteralPath $r15 -Destination $localBase
$javaArgs = @("-Djava.io.tmpdir=$work", '-jar', $apktool)
$stockDecoded = Join-Path $work 'stock-decoded'
$baseDecoded = Join-Path $work 'r15-decoded'
Run $java ($javaArgs + @('d','-r','-p',$frames,'-o',$stockDecoded,$localStock))
Run $java ($javaArgs + @('d','-r','-p',$frames,'-o',$baseDecoded,$localBase))
$proj = (New-Item -ItemType Directory -Path (Join-Path $work 'project')).FullName
foreach ($name in @('apktool.yml','res','unknown')) {
    Copy-Item -Recurse -LiteralPath (Join-Path $src "apktool/$name") -Destination $proj
}
$stockSmali = Join-Path $stockDecoded 'smali'
$baseSmali = Join-Path $baseDecoded 'smali'
Copy-Item -Recurse -LiteralPath $baseSmali -Destination $proj
Run $py @($overlay,'prepare',$stockSmali,$baseSmali,$proj)
$compiled = Join-Path $work 'compiled.apk'
Run $java ($javaArgs + @('b','-p',$frames,'-o',$compiled,$proj))

$javaClasses = (New-Item -ItemType Directory -Path (Join-Path $work 'java-classes')).FullName
$dexDir = (New-Item -ItemType Directory -Path (Join-Path $work 'probe-dex')).FullName
$localJar = Join-Path $work 'android.jar'
Copy-Item -LiteralPath $jar -Destination $localJar
# Keep the JDK 8 language/runtime classes; this SDK stub jar has no lambda bootstrap method.
Run $javac @('-J-Duser.language=en','--release','8','-encoding','UTF-8','-classpath',$localJar,'-d',$javaClasses,
    (Join-Path $PSScriptRoot 'BrowserProbe.java'), (Join-Path $PSScriptRoot 'BrowserRoute.java'),
    (Join-Path $PSScriptRoot 'BrowserHandoff.java'), (Join-Path $PSScriptRoot 'stubs/com/example/piliplus/vr/VrState.java'))
Run $java @('-cp',(Join-Path $bt 'lib/d8.jar'),'com.android.tools.r8.D8','--release','--min-api','29',
    '--lib',$jar,'--output',$dexDir,(Join-Path $javaClasses 'com/example/piliplus/browserprobe/BrowserProbe.class'),
    (Join-Path $javaClasses 'com/example/piliplus/browserprobe/BrowserProbe$BrowserProbeMove.class'),
    (Join-Path $javaClasses 'com/example/piliplus/browserprobe/BrowserHandoff.class'))
$dex = Join-Path $dexDir 'classes.dex'

$mods = Join-Path $src 'deps/openxr_aar/prefab/modules'
$loader = Join-Path $work 'libopenxr_loader.so'
Copy-Item -LiteralPath (Join-Path $mods 'openxr_loader/libs/android.arm64-v8a/libopenxr_loader.so') -Destination $loader
$so = Join-Path $work 'libdreampro-browser.so'
Run (Join-Path $ndkBin 'clang++.exe') @('--target=aarch64-linux-android29','-std=c++17','-O2','-DNDEBUG',
    '-Wall','-Wextra','-Wno-missing-field-initializers','-Werror','-fPIC','-shared','-fvisibility=hidden',
    '-static-libstdc++','-Wl,--exclude-libs,ALL','-Wl,--no-undefined','-Wl,-soname,libdreampro-browser.so',
    '-I',(Join-Path $mods 'headers/include'),(Join-Path $PSScriptRoot 'browser_xr.cpp'),$loader,
    '-llog','-lEGL','-lGLESv3','-ldl','-o',$so)
Run (Join-Path $ndkBin 'llvm-strip.exe') @('--strip-unneeded',$so)

$unsigned = Join-Path $work 'unsigned.apk'
$aligned = Join-Path $work 'aligned.apk'
$signed = Join-Path $work 'r39-verified.apk'
$aapt = Join-Path $bt 'aapt.exe'
$zipalign = Join-Path $bt 'zipalign.exe'
$signer = Join-Path $bt 'lib/apksigner.jar'
Run $py (@($overlay,'pack',$localBase,$compiled,$so,$dex,$unsigned,$aapt) + $flutterArgs)
Run $zipalign @('-p','-f','4',$unsigned,$aligned)
Run $java @('-jar',$signer,'sign','--ks',$key,'--ks-key-alias','pilidreampro',
    '--ks-pass','env:PILI_DREAMPRO_KS_PASS','--key-pass','env:PILI_DREAMPRO_KS_PASS',
    '--min-sdk-version','24','--v4-signing-enabled','false','--out',$signed,$aligned)
$verifySign = @('-jar',$signer,'verify','--min-sdk-version','29','--max-sdk-version','29','--verbose','--print-certs')
$cert = 'e62f4f482a37e6b3f6b1a10566b2540edc8869ba766805ca077377b3813ad3b3'
foreach ($apk in @($localBase,$signed)) {
    $v = @(Run $java ($verifySign + @($apk)))
    $v | Write-Output
    if (-not ($v -match "^Signer #1 certificate SHA-256 digest: $cert\s*$") -or
        -not ($v -match '^Verified using v3 scheme .*: true$') -or -not ($v -match '^Number of signers: 1$')) {
        throw 'API 29 signature/certificate check failed. No update APK released.'
    }
}
Run $zipalign @('-c','-p','4',$signed)
Run $py (@($overlay,'verify',$localBase,$signed,$aapt,$ndkBin,$so) + $flutterArgs)
$outDecoded = Join-Path $work 'r39-decoded'
Run $java ($javaArgs + @('d','-r','-p',$frames,'-o',$outDecoded,$signed))
Run $py @($overlay,'verify_dex',$baseSmali,(Join-Path $outDecoded 'smali'),(Join-Path $outDecoded 'smali_classes2'))
if (Test-Path -LiteralPath $out) { throw 'Output already exists.' }
[IO.File]::Copy($signed, $out, $false)
Get-FileHash -LiteralPath $out -Algorithm SHA256 | Format-List Algorithm,Hash,Path
