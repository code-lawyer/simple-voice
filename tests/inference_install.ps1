param([Parameter(Mandatory=$true)][string]$Work)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
foreach($module in @('Microsoft.PowerShell.Management','Microsoft.PowerShell.Utility')) {
  Import-Module (Join-Path $PSHOME "Modules/$module/$module.psd1") -ErrorAction Stop
}
$Root=Join-Path ([IO.Path]::GetFullPath($Work)) ([Guid]::NewGuid().ToString('N'))
$cache=Join-Path $Root '.downloads'
$existing=Join-Path $Root 'models/fixture'
$source=Join-Path $Root 'source'
New-Item -ItemType Directory -Path $cache,$existing,$source -Force | Out-Null
$nativeTar=Join-Path ([Environment]::SystemDirectory) 'tar.exe'
$Offline=$true
function Get-ChildPath([string]$Path) { return [IO.Path]::GetFullPath((Join-Path $Root $Path)) }
function Set-DownloadStatus([string]$Text) {}
function Test-Files([string]$Directory,$Files) {
  foreach($f in $Files.PSObject.Properties) {
    $path=Join-Path $Directory $f.Name
    if(-not [IO.File]::Exists($path) -or (Get-FileHash -LiteralPath $path).Hash -ne $f.Value) {return $false}
  }
  return $true
}
. (Join-Path $PSScriptRoot '../tools/prepare_inference.ps1')
# Only the device probe is stubbed. Exercise the production cache, digest,
# tar extraction, staging cleanup, replacement and offline recovery paths.
function Test-InferenceLoad([string]$Helper,[string]$Kind,[string]$Directory) {
  if ($script:failProbe) {throw 'fixture-probe-failed'}
  if ([IO.File]::ReadAllText((Join-Path $Directory 'weight.gguf')) -ne 'verified') {throw 'unverified file'}
}
function Resource([string]$Path,[string]$Name) {
  return [pscustomobject]@{name=$Name;size=([IO.FileInfo]$Path).Length;sha=(Get-FileHash -LiteralPath $Path).Hash;folder='.'}
}
$old=Join-Path $existing 'previous.txt'
[IO.File]::WriteAllText($old,'old-install')
$runtime=Join-Path $source 'module.dll'
[IO.File]::WriteAllText($runtime,'test-only')
$archive=Join-Path $cache 'runtime.tar.gz'
& $nativeTar -czf $archive -C $source module.dll
if ($LASTEXITCODE) {throw 'tar fixture'}
$partial=Join-Path $cache 'weight.gguf.partial'
[IO.File]::WriteAllText($partial,'verified')
$pack=[pscustomobject]@{id='polish';folder='fixture';runtime=(Resource $archive 'runtime.tar.gz');
    weights=@((Resource $partial 'weight.gguf'));files=[pscustomobject]@{'module.dll'=(Get-FileHash $runtime).Hash}}
$script:failProbe=$true
foreach($failure in 'bad-hash','probe') {
  [IO.File]::WriteAllText($partial,$(if($failure -eq 'bad-hash'){'corrupt!'}else{'verified'}))
  try { Install-InferencePack $pack 'fixture'; throw 'installation must not succeed' }
  catch {
    if($failure -eq 'bad-hash' -and $_.Exception.Message -notlike '*offline cache missing*') {throw}
    if($failure -eq 'probe' -and $_.Exception.Message -ne 'fixture-probe-failed') {throw}
  }
  if([IO.File]::ReadAllText($old) -ne 'old-install') {throw 'failed preparation damaged active files'}
}
$script:failProbe=$false
Install-InferencePack $pack 'fixture'
if([IO.File]::ReadAllText((Join-Path $existing 'weight.gguf')) -ne 'verified') {throw 'verified replacement missing'}
$previous=@(Get-ChildItem -Path "$existing.previous-*" -Directory)
if($previous.Count -ne 1 -or [IO.File]::ReadAllText((Join-Path $previous[0].FullName 'previous.txt')) -ne 'old-install') {throw 'rollback copy missing'}
if(@(Get-ChildItem -LiteralPath $cache -Directory -Filter 'inference-*').Count) {throw 'staging left behind'}
if(-not [IO.File]::Exists((Join-Path $existing 'verified-pack.json'))) {throw 'manifest missing'}
$interrupted=$existing+'.previous-'+[Guid]::NewGuid().ToString('N')
Move-Item -LiteralPath $existing -Destination $interrupted
Move-Item -LiteralPath $archive -Destination ($archive+'.held')
Install-InferencePack $pack 'fixture'
if([IO.Directory]::Exists($interrupted) -or -not [IO.File]::Exists((Join-Path $existing 'weight.gguf'))) {throw 'power-loss recovery failed'}
Write-Host 'Verified offline failure, retained partial, failed probe, independent replacement and preserved previous pack.'

# A mandatory download error must also stop a nested setup script. Otherwise
# setup could launch an older, unverified runtime after a failed repair.
$empty = Join-Path $Root 'missing-required'
New-Item -ItemType Directory -Path $empty | Out-Null
$requiredFailed = $false
try {
  & (Join-Path $PSScriptRoot '../tools/download_models.ps1') -Root $empty -ForPackage -Offline
} catch {
  if ($_.Exception.Message -notmatch 'Verified cache is missing for runtime') { throw }
  $requiredFailed = $true
}
if (-not $requiredFailed) { throw 'Setup continued after missing required runtime' }
