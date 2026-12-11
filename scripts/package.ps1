# 仅组装玩家安装所需文件、说明与许可证；源码和开发资料通过GitHub单独提供。
param(
  # 指定测试主题时使用独立目录；auto-white 为按 Luma 配置解析白亮度的修正版，不改版本号。
  [ValidateSet('hdr-ui','hdr-ui-auto-white')][string]$TestVariant,
  # 已完成验证的构建目录；独立预览占用共用输出时，可从隔离构建封包。
  [string]$BuildDirectory='build/release'
)
$ErrorActionPreference='Stop'
$projectRoot=Split-Path $PSScriptRoot -Parent
Set-Location -LiteralPath $projectRoot
$buildRoot=[IO.Path]::GetFullPath($BuildDirectory,$projectRoot)
$releaseRoot=Join-Path $projectRoot 'artifacts/release'
if($TestVariant){$releaseRoot=Join-Path $projectRoot "artifacts/test-releases/$TestVariant"}
$modRoot=Join-Path $releaseRoot 'DivaInGameSearch'
if(Test-Path -LiteralPath $modRoot){
  $resolvedTarget=[IO.Path]::GetFullPath($modRoot)
  $expectedParent=[IO.Path]::GetFullPath($releaseRoot)
  if([IO.Path]::GetDirectoryName($resolvedTarget) -ne $expectedParent -or -not $resolvedTarget.StartsWith($projectRoot+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)){ throw '发行暂存目录超出本项目，已拒绝清理。' }
  Remove-Item -LiteralPath $resolvedTarget -Recurse -Force
}
New-Item -ItemType Directory -Force $modRoot,(Join-Path $modRoot 'data'),(Join-Path $modRoot 'licenses') | Out-Null
foreach($file in @('DivaInGameSearch.dll','DivaTextureDecoder.dll')){
  $inputFile=Join-Path $buildRoot $file
  if(-not (Test-Path -LiteralPath $inputFile)){ throw "缺少已构建文件：$file" }
  Copy-Item -LiteralPath $inputFile -Destination $modRoot -Force
}
$assetBridge=Join-Path $buildRoot 'module-assets/MmlCpkBridge.dll'
if(-not (Test-Path -LiteralPath $assetBridge)){ throw '缺少 NativeAOT 官方 CPK 读取组件 MmlCpkBridge.dll。' }
Copy-Item -LiteralPath $assetBridge -Destination $modRoot -Force
Copy-Item -LiteralPath config/config.toml -Destination (Join-Path $modRoot 'config.toml') -Force
Copy-Item -LiteralPath settings.default.ini,LICENSE,THIRD_PARTY_NOTICES.md -Destination $modRoot -Force
# 玩家说明写成 CRLF 和带 BOM 的 UTF-8，旧版记事本也能正确显示中文。
foreach($readme in @('README.zh-CN.txt','README.en.txt')){
  $readmeText=[IO.File]::ReadAllText((Join-Path $projectRoot "config/$readme")).Replace("`r`n","`n").Replace("`n","`r`n")
  [IO.File]::WriteAllText((Join-Path $modRoot $readme),$readmeText,[Text.UTF8Encoding]::new($true))
}
Copy-Item -LiteralPath data/base_pv_db.txt,data/dlc_pv_db.txt,data/song_metadata.toml -Destination (Join-Path $modRoot 'data') -Force
Copy-Item -LiteralPath third_party/vendor/imgui/LICENSE.txt -Destination (Join-Path $modRoot 'licenses/ImGui.txt') -Force
Copy-Item -LiteralPath third_party/vendor/detours-source/LICENSE.md -Destination (Join-Path $modRoot 'licenses/Detours.md') -Force
Copy-Item -LiteralPath third_party/vendor/licenses/DivaModLoader.md -Destination (Join-Path $modRoot 'licenses/DivaModLoader.md') -Force
Copy-Item -LiteralPath third_party/vendor/licenses/toml++.txt -Destination (Join-Path $modRoot 'licenses/toml++.txt') -Force
Copy-Item -LiteralPath third_party/vendor/licenses/NewClassics.txt -Destination (Join-Path $modRoot 'licenses/NewClassics.txt') -Force
Copy-Item -LiteralPath third_party/vendor/licenses/ReDIVA.txt -Destination (Join-Path $modRoot 'licenses/ReDIVA.txt') -Force
Copy-Item -LiteralPath third_party/vendor/licenses/QuantumSwitch.txt,third_party/vendor/licenses/MikuMikuSwitchPlugin.txt -Destination (Join-Path $modRoot 'licenses') -Force
Copy-Item -LiteralPath third_party/vendor/miniz/LICENSE -Destination (Join-Path $modRoot 'licenses/miniz.txt') -Force
Copy-Item -LiteralPath third_party/vendor/mml-cpk/LICENSE.md -Destination (Join-Path $modRoot 'licenses/MikuMikuLibrary.md') -Force
Copy-Item -LiteralPath third_party/vendor/mml-cpk/COPYRIGHT.md -Destination (Join-Path $modRoot 'licenses/MikuMikuLibrary-Dependencies.md') -Force
# 仅提取 bcdec 的许可证文本，避免将源码放入玩家安装包。
$bcdecSource=[IO.File]::ReadAllText((Join-Path $projectRoot 'third_party/vendor/bcdec/bcdec.h'))
$licenseStart=$bcdecSource.LastIndexOf('/* LICENSE:')
if($licenseStart -lt 0){ throw '未找到 bcdec 许可证。' }
[IO.File]::WriteAllText((Join-Path $modRoot 'licenses/bcdec.txt'),$bcdecSource.Substring($licenseStart),[Text.UTF8Encoding]::new($false))
# 显式允许清单防止源码、开发文档、截图、研究脚本或预览程序再次混入玩家包。
$allowed=@('DivaInGameSearch.dll','MmlCpkBridge.dll','DivaTextureDecoder.dll','config.toml','settings.default.ini','README.zh-CN.txt','README.en.txt','LICENSE','THIRD_PARTY_NOTICES.md','data/base_pv_db.txt','data/dlc_pv_db.txt','data/song_metadata.toml','licenses/ImGui.txt','licenses/Detours.md','licenses/DivaModLoader.md','licenses/toml++.txt','licenses/NewClassics.txt','licenses/ReDIVA.txt','licenses/QuantumSwitch.txt','licenses/MikuMikuSwitchPlugin.txt','licenses/miniz.txt','licenses/MikuMikuLibrary.md','licenses/MikuMikuLibrary-Dependencies.md','licenses/bcdec.txt')
if($TestVariant){
  Copy-Item -LiteralPath config/HDR_UI_TEST.zh-CN.txt -Destination (Join-Path $modRoot 'HDR_UI_TEST.zh-CN.txt') -Force
  $allowed+='HDR_UI_TEST.zh-CN.txt'
}
$actual=@(Get-ChildItem -LiteralPath $modRoot -Recurse -File | ForEach-Object {[IO.Path]::GetRelativePath($modRoot,$_.FullName).Replace('\','/')})
if(@(Compare-Object $allowed $actual).Count){throw '安装包文件与允许清单不一致，已拒绝打包。'}
$cfgText=[IO.File]::ReadAllText((Join-Path $projectRoot 'config/config.toml'))
$verMatch=[regex]::Match($cfgText,'(?m)^\s*version\s*=\s*"([^"]+)"')
$pkgVer=if($verMatch.Success){ $verMatch.Groups[1].Value } else { '1.3.7' }
$zip=Join-Path $releaseRoot "DivaInGameSearch-$pkgVer-win64.zip"
if($TestVariant){$zip=Join-Path $releaseRoot "DivaInGameSearch-$pkgVer-win64-$TestVariant-test.zip"}
Compress-Archive -LiteralPath $modRoot -DestinationPath $zip -Force
$utf8=[Text.UTF8Encoding]::new($false)
[IO.File]::WriteAllText(($zip+'.sha256'),(Get-FileHash $zip -Algorithm SHA256).Hash+'  '+[IO.Path]::GetFileName($zip)+"`n",$utf8)
Write-Output "玩家安装包已生成：$zip"
Write-Output "安装包 SHA-256：$((Get-FileHash $zip -Algorithm SHA256).Hash)"
Write-Output '仅含三个DLL、必要配置、两份检索数据、玩家说明和许可证；不含源码、开发文档、截图、研究脚本或预览程序。'
