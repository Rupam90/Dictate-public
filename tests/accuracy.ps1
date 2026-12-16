param([string[]]$Apps=@('Dictate.exe'), [switch]$Fast)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
Add-Type -AssemblyName System.Speech
# Count substitutions, insertions and deletions in the English test phrases.
function Get-WordErrors([string]$Reference,[string]$Hypothesis) {
    $actual=@($Hypothesis -split '[^a-zA-Z0-9]+' | Where-Object { $_ })
    $cost=0..$actual.Count
    foreach ($word in ($Reference -split '[^a-zA-Z0-9]+')) {
        if (!$word) { continue }
        $diagonal=$cost[0]
        $cost[0]++
        for ($j=1; $j -le $actual.Count; $j++) {
            $old=$cost[$j]
            $cost[$j]=[Math]::Min(1+[Math]::Min($old,$cost[$j-1]),$diagonal+[int]($word -ne $actual[$j-1]))
            $diagonal=$old
        }
    }
    return $cost[-1]
}
$phrases=@(
    'Use Moonshine Tiny for local speech recognition.',
    'Switch to the Moonshine Tiny streaming model.',
    'The Moonshine model runs on my computer.',
    'Compare the tiny model with the larger one.',
    'Make the blue wave smaller when I speak.',
    'Open the wave file and check the audio.',
    'Move the waveform to the top of the screen.',
    'What is my moon sign?',
    'We are dining in the dining room.',
    'The band got rave reviews after the show.',
    'We went to a rave last night.',
    'This is very very important.',
    'Run git status and show me the git diff.',
    'Open the TypeScript file on GitHub.'
)
$speech=New-Object System.Speech.Synthesis.SpeechSynthesizer
if ($Fast) {
    $speech.Rate=4
    $phrases+=@(
        'Can you tell me why Moonshine is missing words when I speak quickly?',
        'I want to improve the accuracy without losing performance.',
        'Try the small streaming model and compare it with Moonshine Tiny.',
        'Please check the microphone and make sure it is using the right device.',
        'Open the settings and change the default input to the external microphone.',
        'There is only one sane way to fix this.',
        'We visited one saint on the way home.',
        'When I speak fast it skips a few words here and there and sometimes it adds extra words.'
    )
}
$fmt=New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo(16000,[System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen,[System.Speech.AudioFormat.AudioChannel]::Mono)
$temp=Join-Path $root ('build\accuracy-'+[guid]::NewGuid().ToString('N')+'.wav')
try {
    foreach ($voice in $speech.GetInstalledVoices()) {
        if (!$voice.Enabled -or $voice.VoiceInfo.Culture.TwoLetterISOLanguageName -ne 'en') { continue }
        $speech.SelectVoice($voice.VoiceInfo.Name)
        foreach ($phrase in $phrases) {
            $speech.SetOutputToWaveFile($temp,$fmt)
            $speech.Speak($phrase)
            $speech.SetOutputToNull()
            foreach ($name in $Apps) {
                $app=Join-Path $root $name
                $timer=[Diagnostics.Stopwatch]::StartNew()
                $lines=& $app --wav $temp | Out-String -Stream
                $timer.Stop()
                if ($LASTEXITCODE -notin 0,2 -or !($lines -match '^Draft  ') -or !($lines -match '^Final  ')) {
                    throw "Failed decoding with $app"
                }
                $terminal=($lines -match '^Terminal  ' -replace '^Terminal  ','') -join ''
                [pscustomobject]@{
                    Voice=$speech.Voice.Name
                    Phrase=$phrase
                    App=$name
                    Rate=$speech.Rate
                    ElapsedMs=$timer.ElapsedMilliseconds
                    FirstLive=($lines -match '^Live  ' | Select-Object -First 1) -replace '^Live  (\d+) ms.*','$1'
                    Stats=($lines -match ' s audio ') -join ''
                    Draft=($lines -match '^Draft  ' -replace '^Draft  ','')[0]
                    Terminal=$terminal
                    ReferenceWords=[regex]::Matches($phrase,'[a-zA-Z0-9]+').Count
                    TerminalErrors=$(if ($lines -match '^Terminal  ') { Get-WordErrors $phrase $terminal })
                    Final=($lines -match '^Final  ' -replace '^Final  ','')[0]
                }
            }
        }
    }
} finally {
    $speech.Dispose()
    if (Test-Path -LiteralPath $temp) { Remove-Item -LiteralPath $temp }
}
