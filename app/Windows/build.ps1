# Builds the Windows app and its setup: build\windows\setup\EasyNetworkedAudio-<version>-Setup.exe and the .sha256 the updater reads.
# -NoSetup stops after the program itself (build\windows\publish). Needs Visual Studio with C++ and the .NET 10 SDK.
param([switch]$NoSetup)
$ErrorActionPreference = 'Stop'; Set-Location "$PSScriptRoot\..\.."; $version = (Get-Content VERSION).Trim(); $out = "$PWD\build\windows"
function Ran($what) { if ($LASTEXITCODE) { throw "$what failed ($LASTEXITCODE)" } }
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set" | ForEach-Object { if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($Matches[1])" $Matches[2] } }; Ran 'vcvars64'
Remove-Item Env:Platform -ErrorAction Ignore # vcvars sets it, and MSBuild would take it for ours
msbuild app\Windows\EasyNetworkedAudio.sln /m /nologo /v:m /p:Configuration=Release /p:Platform=x64; Ran 'ena.dll'
if (Test-Path "$out\publish") { Remove-Item "$out\publish" -Recurse }
dotnet publish app\Windows\App\EasyNetworkedAudio.csproj -c Release -p:Platform=x64 -p:IlcUseEnvironmentalTools=true -o "$out\publish" --nologo -v m; Ran 'dotnet publish'
Remove-Item "$out\publish\*.pdb"; Copy-Item LICENSE, LICENSE-EXCEPTION.md, THIRD_PARTY_NOTICES.md "$out\publish"
# The full texts of what THIRD_PARTY_NOTICES.md names, from the very packages that were built in
$to = New-Item "$out\publish\licenses" -ItemType Directory; $sdk = Split-Path (Get-Command dotnet).Source; Copy-Item "$sdk\LICENSE.txt" "$to\dotnet-license.txt"; Copy-Item "$sdk\ThirdPartyNotices.txt" "$to\dotnet-notices.txt"
$got = Get-Content "$out\obj\app\project.assets.json" -Raw | ConvertFrom-Json; $packages = $got.packageFolders.PSObject.Properties.Name | Select-Object -First 1
foreach ($x in $got.libraries.PSObject.Properties) { if ($x.Name -match '^(Microsoft\.WindowsAppSDK\.(WinUI|Runtime|InteractiveExperiences|Foundation)|Microsoft\.Web\.WebView2)/') { foreach ($f in 'license.txt', 'NOTICE.txt') { $file = "$packages$($x.Value.path)\$f"; if (Test-Path $file) { Copy-Item $file "$to\$($Matches[1])-$f" } } } }
if ($NoSetup) { return }
# Inno Setup, one known version, into the build folder only
$inno = "$out\tools\inno-7.1.1"
if (-not (Test-Path "$inno\ISCC.exe")) {
    New-Item "$out\tools" -ItemType Directory -Force | Out-Null; $exe = "$out\tools\innosetup.exe"; $ProgressPreference = 'SilentlyContinue'
    Invoke-WebRequest https://github.com/jrsoftware/issrc/releases/download/is-7_1_1/innosetup-7.1.1-x64.exe -OutFile $exe -UseBasicParsing
    if ((Get-FileHash $exe).Hash -ne '8a5a6711c3766a6e5fb74f280ba0e3551e719ce94538d901fdbd1f8f9920b3f0') { throw 'Inno Setup is not the file we know' }
    $p = Start-Process $exe "/PORTABLE=1 /CURRENTUSER /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /DIR=`"$inno`"" -Wait -PassThru; if ($p.ExitCode) { throw "Inno Setup: $($p.ExitCode)" }
}
& "$inno\ISCC.exe" /Qp "/DVersion=$version" "/DFiles=$out\publish" "/DOut=$out\setup" app\Windows\setup.iss; Ran 'Inno Setup'
$setup = "$out\setup\EasyNetworkedAudio-$version-Setup.exe"; Set-Content "$setup.sha256" ((Get-FileHash $setup -Algorithm SHA256).Hash.ToLower() + "  EasyNetworkedAudio-$version-Setup.exe") -NoNewline
"Ready: $setup ({0:N1} MB)" -f ((Get-Item $setup).Length / 1MB)
