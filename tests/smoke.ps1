param([switch]$Stage,[switch]$FastDesktop,[switch]$Lite)
$ErrorActionPreference='Stop'
Set-Location -LiteralPath (Split-Path -Parent $PSScriptRoot)
Add-Type -AssemblyName System.Speech
$app=Join-Path (Get-Location) 'Dictate.exe'
if ($Stage) { $app=Join-Path (Get-Location) 'Dictate-stage.exe' }
if ($FastDesktop) { $app=Join-Path (Get-Location) 'Dictate-fast.exe' }
if ($Lite) { $app=Join-Path (Get-Location) 'Dictate-lite.exe' }
$speech=New-Object System.Speech.Synthesis.SpeechSynthesizer
$fmt=New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo(16000,[System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen,[System.Speech.AudioFormat.AudioChannel]::Mono)
$temp=Join-Path (Get-Location) ('build\speech-'+[guid]::NewGuid().ToString('N')+'.wav')
try {
    $speech.SetOutputToWaveFile($temp,$fmt)
    $speech.Speak('Open the TypeScript file in the source folder. Fix the login bug, run the unit tests, and show me the git diff.')
    $speech.SetOutputToNull()
    $result=& $app --wav $temp | Out-String -Stream
    $result
    if ($LASTEXITCODE -ne 0 -or !($result -match '^Live  .+') -or !($result -match '^Final  .*(login|tests)')) {
        throw 'Expected a live preview and a recognizable final transcript.'
    }
    $draft = ($result -match '^Draft  ') -replace '^Draft  ',''
    $final = ($result -match '^Final  ') -replace '^Final  ',''
    $terminal = ($result -match '^Terminal  ') -replace '^Terminal  ',''
    if (@($result -match '^Live  ').Count -lt 2 -or $draft[0] -cne $final[0] -or $terminal[0] -cne $final[0]) {
        throw 'Expected progressive output matching the final synthetic test phrase.'
    }
    $data=[IO.File]::ReadAllBytes($temp)
    $start=[Text.Encoding]::ASCII.GetString($data).IndexOf('data')+8
    if ($start -lt 8) { throw 'Missing WAV data' }
    [Array]::Clear($data,$start,$data.Length-$start)
    [IO.File]::WriteAllBytes($temp,$data)
    $silent=& $app --wav $temp | Out-String -Stream
    if ($LASTEXITCODE -ne 2 -or ($silent -match '^Final  .+')) { throw 'Expected an empty result for silence.' }
    [IO.File]::WriteAllBytes($temp,[byte[]](0,1,2))
    & $app --wav $temp | Out-Host
    if ($LASTEXITCODE -ne 1) { throw 'Truncated WAV was accepted.' }
    Write-Output 'Passed speech, silence, and truncated file checks.'
} finally {
    $speech.Dispose()
    if (Test-Path -LiteralPath $temp) { Remove-Item -LiteralPath $temp }
}
