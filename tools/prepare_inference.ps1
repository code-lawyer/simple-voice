# Loaded only by download_models.ps1 for installation or explicit repair.
# CPU and streaming assets have already been verified independently.
function Get-InferenceChildPath([string]$Relative) {
  if (Get-Command Get-ModelChildPath -ErrorAction SilentlyContinue) { return Get-ModelChildPath $Relative }
  return Get-ChildPath $Relative
}

function Test-InferenceResource($File, [string]$Path) {
  return [IO.File]::Exists($Path) -and ([IO.FileInfo]$Path).Length -eq [long]$File.size -and
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -eq $File.sha
}

function Get-InferenceResource($File) {
  $path = Get-InferenceChildPath ('.downloads/' + $File.name)
  if (Test-InferenceResource $File $path) { return $path }
  $part = $path + '.partial'
  if (-not (Test-InferenceResource $File $part)) {
    if ($Offline) { throw "Verified offline cache missing for $($File.name)" }
    if ([IO.File]::Exists($part) -and ([IO.FileInfo]$part).Length -ge [long]$File.size) {
      Move-Item -LiteralPath $part -Destination ($part + '.bad-' + [guid]::NewGuid().ToString('N'))
    }
    $size = [math]::Ceiling([long]$File.size / 1MB)
    $message = "正在准备 $($File.name) ($size MiB)"
    Set-DownloadStatus $message
    Write-Host $message
    # Only an interrupted online fetch schedules one retry during a later
    # speech session. Offline setup and unsuitable hardware never opt in.
    $marker = Get-InferenceChildPath '.downloads/inference-retry.pending'
    [IO.File]::WriteAllText($marker,'pending')
    $options = @('--proto','=https','--proto-redir','=https','--fail','--location','--retry','2',
                 '--user-agent','Mozilla/5.0 SimpleVoice/1.0',
                 '--connect-timeout','20','--max-time','1800','--max-filesize',"$($File.size)",'--progress-bar')
    & $nativeCurl @options --continue-at - --output $part $File.url
    if ($LASTEXITCODE -eq 33) {
      if ([IO.File]::Exists($part)) { Move-Item -LiteralPath $part -Destination ($part + '.old-' + [guid]::NewGuid().ToString('N')) }
      & $nativeCurl @options --output $part $File.url
    }
    if ($LASTEXITCODE) { throw "Download interrupted for $($File.name) ($LASTEXITCODE)" }
  }
  if (-not (Test-InferenceResource $File $part)) {
    if ([IO.File]::Exists($part)) { Move-Item -LiteralPath $part -Destination ($part + '.bad-' + [guid]::NewGuid().ToString('N')) }
    throw "Size or SHA-256 mismatch for $($File.name)"
  }
  Move-Item -LiteralPath $part -Destination $path -Force
  return $path
}

function New-SpeechProbe([string]$Path) {
  # No microphone, user content, network voice or third-party audio files.
  Add-Type -AssemblyName System.Speech
  $voice = New-Object System.Speech.Synthesis.SpeechSynthesizer
  $buffer = New-Object IO.MemoryStream
  try {
    $voices = @($voice.GetInstalledVoices() | Where-Object { $_.Enabled -and $_.VoiceInfo.Culture.Name -match '^(zh-CN|en-)' })
    if (-not $voices.Count) { throw 'No compatible local Windows voice for the calibration phrase.' }
    $voice.SelectVoice($voices[0].VoiceInfo.Name)
    $format = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo(16000,
      [System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen, [System.Speech.AudioFormat.AudioChannel]::Mono)
    $voice.SetOutputToAudioStream($buffer,$format)
    if ($voices[0].VoiceInfo.Culture.Name -eq 'zh-CN') { $voice.Speak('你好世界') } else { $voice.Speak('Hello world') }
    $voice.SetOutputToNull()
    [IO.File]::WriteAllBytes($Path,$buffer.ToArray())
  } finally { $voice.Dispose(); $buffer.Dispose() }
}

function Test-InferenceLoad([string]$Helper, [string]$Kind, [string]$Directory) {
  $cliKind = if ($Kind -eq 'asr_17b') { 'asr17b' } else { $Kind }
  $info = New-Object Diagnostics.ProcessStartInfo
  $info.FileName = $Helper
  $info.Arguments = $cliKind + ' "' + $Directory + '"'
  $info.UseShellExecute = $false
  $info.CreateNoWindow = $true
  $info.RedirectStandardError = $true
  $info.RedirectStandardOutput = $true
  $process = [Diagnostics.Process]::Start($info)
  try {
    $errors = $process.StandardError.ReadToEndAsync()
    $report = $process.StandardOutput.ReadToEndAsync()
    if (-not $process.WaitForExit(90000)) { $process.Kill(); throw "Calibration timeout ($Kind)" }
    if ($process.ExitCode -ne 0) {
      $why = ($errors.Result.Trim() -split "\r?\n")[-1]
      throw "Calibration failed ($Kind, $($process.ExitCode)): $why"
    }
    Write-Host "$Kind $($report.Result.Trim())"
  } finally { $process.Dispose() }
}

function Install-InferencePack($Pack,[string]$Helper) {
  $destination = Get-InferenceChildPath ('models/' + $Pack.folder)
  # Recover a known compatible pack after a power loss between the two
  # directory moves. Never follow a path supplied by an old manifest.
  if (-not [IO.Directory]::Exists($destination) -and [IO.Directory]::Exists((Split-Path -Parent $destination))) {
    $saved = @(Get-ChildItem -LiteralPath (Split-Path -Parent $destination) -Directory -Filter ($Pack.folder + '.previous-*') |
      Where-Object { $_.Name -match '\.previous-[a-f0-9]{32}$' -and -not ($_.Attributes -band [IO.FileAttributes]::ReparsePoint) } |
      Sort-Object LastWriteTimeUtc -Descending)
    foreach ($prior in $saved) {
      if (-not (Test-Files $prior.FullName $Pack.files)) { continue }
      $valid = $true
      foreach ($file in $Pack.weights) {
        if (-not (Test-InferenceResource $file (Join-Path $prior.FullName $file.name))) { $valid = $false }
      }
      if ($valid) {
        Test-InferenceLoad $Helper $Pack.id $prior.FullName
        Move-Item -LiteralPath $prior.FullName -Destination $destination
        return
      }
    }
  }
  $installed = Test-Files $destination $Pack.files
  foreach ($file in $Pack.weights) {
    if (-not (Test-InferenceResource $file (Join-Path $destination $file.name))) { $installed = $false }
  }
  if ($installed -and (($Pack.id -ne 'asr' -and $Pack.id -ne 'asr_17b') -or [IO.File]::Exists((Join-Path $destination 'probe.pcm')))) {
    Test-InferenceLoad $Helper $Pack.id $destination
    return
  }
  $cache = Get-InferenceChildPath '.downloads'
  $required = 512MB
  foreach ($file in (@($Pack.runtime) + @($Pack.weights))) {
    $required += [long]$file.size
    if (-not [IO.File]::Exists((Join-Path $cache $file.name))) { $required += [long]$file.size }
  }
  $drive = New-Object IO.DriveInfo([IO.Path]::GetPathRoot($destination))
  if ($drive.AvailableFreeSpace -lt $required) { throw "Insufficient space. Need $([math]::Ceiling($required / 1MB)) MiB" }
  $archive = Get-InferenceResource $Pack.runtime
  $stage = Get-InferenceChildPath ('.downloads/inference-' + [Guid]::NewGuid().ToString('N'))
  $payload = Join-Path $stage 'payload'
  $unpack = Join-Path $stage 'runtime'
  New-Item -ItemType Directory -Path $payload,$unpack -Force | Out-Null
  try {
    & $nativeTar -xf $archive -C $unpack
    if ($LASTEXITCODE) { throw "Cannot unpack $($Pack.runtime.name)" }
    $source = Join-Path $unpack $Pack.runtime.folder
    # No CLI, RPC backend or unrelated plug-ins are installed.
    foreach ($entry in $Pack.files.PSObject.Properties) {
      $target = Join-Path $payload $entry.Name
      New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
      Copy-Item -LiteralPath (Join-Path $source $entry.Name) -Destination $target
    }
    if (-not (Test-Files $payload $Pack.files)) { throw 'Runtime verification failed' }
    foreach ($file in $Pack.weights) {
      $verified = Get-InferenceResource $file
      Copy-Item -LiteralPath $verified -Destination (Join-Path $payload $file.name)
    }
    if ($Pack.id -eq 'asr' -or $Pack.id -eq 'asr_17b') { New-SpeechProbe (Join-Path $payload 'probe.pcm') }
    Set-DownloadStatus "正在本机验证 $($Pack.id)…"
    Test-InferenceLoad $Helper $Pack.id $payload
    $Pack | ConvertTo-Json -Depth 8 | Set-Content -Encoding UTF8 -LiteralPath (Join-Path $payload 'verified-pack.json')
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $destination) | Out-Null
    $previous = $null
    if ([IO.Directory]::Exists($destination)) {
      $previous = $destination + '.previous-' + [Guid]::NewGuid().ToString('N')
      Move-Item -LiteralPath $destination -Destination $previous
    }
    try { Move-Item -LiteralPath $payload -Destination $destination }
    catch {
      if ($previous -and -not [IO.Directory]::Exists($destination)) { Move-Item -LiteralPath $previous -Destination $destination }
      throw
    }
    if (-not $Offline) {
      Remove-Item -LiteralPath $archive -Force -ErrorAction SilentlyContinue
      foreach ($file in $Pack.weights) {
        $cached = Get-InferenceChildPath ('.downloads/' + $file.name)
        if ([IO.File]::Exists($cached)) { Remove-Item -LiteralPath $cached -Force -ErrorAction SilentlyContinue }
      }
    }
  } finally {
    $item = Get-Item -LiteralPath $stage -Force
    if ($item.FullName -ne $stage -or $item.Parent.FullName -ne $cache -or $item.Name -notmatch '^inference-[a-f0-9]{32}$' -or
        ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        @(Get-ChildItem -LiteralPath $stage -Force -Recurse -Attributes ReparsePoint -ErrorAction Stop).Count) {
      throw 'Unsafe inference staging directory'
    }
    Remove-Item -LiteralPath $item.FullName -Force -Recurse
  }
}

function Initialize-InferencePacks {
  $helper = Get-ChildPath 'voiceime_inference.exe'
  if (-not [IO.File]::Exists($helper)) {
    $fallbackHelper = Join-Path (Split-Path -Parent $PSScriptRoot) 'voiceime_inference.exe'
    if ([IO.File]::Exists($fallbackHelper)) { $helper = $fallbackHelper }
  }
  if (-not [IO.File]::Exists($helper)) { throw 'Missing inference helper' }
  New-Item -ItemType Directory -Force -Path (Get-InferenceChildPath '.downloads') | Out-Null
  $lockFile = [IO.File]::Open((Get-InferenceChildPath '.downloads/inference.lock'),'OpenOrCreate','ReadWrite','None')
  try {
    $capacity = [int](& $helper capacity)
    if ($LASTEXITCODE) { throw 'Could not check hardware capabilities' }
    Write-Host '本地语音资源按设备能力准备。旗舰显卡识别（1.7B）约 1.44 GiB（轻量 0.6B 约 633 MiB），智能纠错（4B）约 2.56 GiB。'
    $transferFailed = $false
    $asrReady = $false
    $asr17bError = $null
    $asr17bTransferFailed = $false
    # Prefer flagship 1.7B ASR on GPUs with >= 2.6 GiB VRAM; fall back to 0.6B automatically.
    $ordered = @()
    foreach ($id in @('asr_17b','asr','polish')) {
      $match = $manifest.inference | Where-Object { $_.id -eq $id }
      if ($match) { $ordered += $match }
    }
    foreach ($pack in $ordered) {
      if ($pack.id -eq 'asr' -and $asrReady) { continue }
      $flag = if ($pack.id -eq 'asr_17b') { 4 } elseif ($pack.id -eq 'asr') { 1 } else { 2 }
      if (-not ($capacity -band $flag)) { Write-Host "Skipping $($pack.id) on this device."; continue }
      try {
        Install-InferencePack $pack $helper
        if ($pack.id -eq 'asr_17b' -or $pack.id -eq 'asr') {
          $asrReady = $true
          if ($pack.id -eq 'asr' -and $asr17bError) {
            Write-Host "Flagship 1.7B unavailable ($asr17bError); using 0.6B GPU ASR fallback."
            $asr17bError = $null
            $asr17bTransferFailed = $false
          }
        }
      } catch {
        $interrupted = $_.Exception.Message -like '*Download interrupted*'
        if ($pack.id -eq 'asr_17b') {
          $asr17bError = "$($pack.id) - $($_.Exception.Message)"
          $asr17bTransferFailed = $interrupted
        } else {
          if ($interrupted) { $transferFailed = $true }
          Write-Output "$($pack.id) - $($_.Exception.Message)"
        }
      }
    }
    if (-not $asrReady -and $asr17bError) {
      if ($asr17bTransferFailed) { $transferFailed = $true }
      Write-Output $asr17bError
    }
    $marker = Get-InferenceChildPath '.downloads/inference-retry.pending'
    if (-not $Offline -and -not $transferFailed -and [IO.File]::Exists($marker)) {
      Remove-Item -LiteralPath $marker -Force
    }
  } finally { $lockFile.Dispose() }
}
