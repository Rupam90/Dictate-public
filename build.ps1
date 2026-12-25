param([switch]$Stage,[switch]$Test,[switch]$Tiny,[switch]$Parakeet,[switch]$MoonshineSmall,[switch]$FastDesktop,[switch]$Lite)
$ErrorActionPreference = 'Stop'
if ($FastDesktop -and ($Stage -or $Lite -or $Tiny -or $MoonshineSmall)) {
    throw 'FastDesktop builds a separate Parakeet executable. Omit Stage, Lite and Moonshine switches.'
}
if ($Lite -and ($Stage -or $Tiny -or $MoonshineSmall)) {
    throw 'Lite builds a separate low-CPU Parakeet executable. Omit Stage and Moonshine switches.'
}
Set-Location -LiteralPath $PSScriptRoot
foreach ($dir in 'runtime','build') {
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
}

function Get-VerifiedAsset([string]$File, [string]$Url, [string]$Sha256) {
    if (!(Test-Path -LiteralPath $File)) {
        $part = "$File.$([guid]::NewGuid().ToString('N')).part"
        try {
            curl.exe -fsSL --retry 2 --max-time 1200 -o $part $Url
            if ($LASTEXITCODE) { throw "Could not download $File" }
            if ((Get-FileHash -LiteralPath $part).Hash -ne $Sha256) { throw "Wrong SHA256 for $File" }
            Move-Item -LiteralPath $part -Destination $File
        } finally {
            if (Test-Path -LiteralPath $part) { Remove-Item -LiteralPath $part }
        }
        return
    }
    if ((Get-FileHash -LiteralPath $File).Hash -ne $Sha256) {
        throw "Wrong SHA256 for $File"
    }
}

function Test-PreparedEncoder {
    $graph=Get-Item -LiteralPath "$modelDir\ready.onnx" -ErrorAction SilentlyContinue
    $weights=Get-Item -LiteralPath "$modelDir\ready.data" -ErrorAction SilentlyContinue
    return ($graph.Length -eq 1004393 -and $weights.Length -eq 652502016)
}
if (($Tiny -and $MoonshineSmall) -or ($Parakeet -and ($Tiny -or $MoonshineSmall))) {
    throw 'Choose only one speech model.'
}
$Parakeet = !($Tiny -or $MoonshineSmall)
if ($Parakeet) {
    $include='https://raw.githubusercontent.com/microsoft/onnxruntime/v1.23.2/include/onnxruntime/core/session'
    $headers=@{
        'onnxruntime_cxx_api.h' = '08AE3698D11D90590A0A777AD97E58172B8735FCBE27EDCC8A7B94AA018E5DE9'
        'onnxruntime_cxx_inline.h' = '226F883503ADE7299F9474018A070DC94091C1541BCC6D419599EEA0C2EE578E'
        'onnxruntime_c_api.h' = '71125E66180A991D65C9BDBAD4AA20DAAA1F7A48C7A5C0FA5F18F250AC839A02'
        'onnxruntime_ep_c_api.h' = 'B92778F50C36ECDF53D0344E0129A78B306AFED653F81BBA8A9597E3E6E9546F'
        'onnxruntime_float16.h' = '6C4DB3D1954B266C4FEBE413351AF86CAC922E3448538E7E452E51D646E56A4A'
    }
    foreach ($name in $headers.Keys) {
        Get-VerifiedAsset "build\$name" "$include/$name" $headers[$name]
    }
    $modelDir='models\parakeet-unified-en-0.6b'
    New-Item -ItemType Directory -Path $modelDir -Force | Out-Null
    $base='https://huggingface.co/laniakita/parakeet-unified-en-0.6b-ONNX/resolve/7516e8f6b926df4cb271f27ae02747fb2ab69040'
    $ready=Test-PreparedEncoder
    $modelFiles=@{
        'vocab.txt' = 'AE61C9B743CB47C04CE6FB130444210646ED0F40C953C77EE1855185960AF94F'
        'decoder_joint.int8.onnx' = '7f76ad5f35035f25630075699c6c942a2c0c05ff42cb398f966f3c256d148e1e'
        'encoder.int8.onnx' = 'c81adfab77634e00c1668a221a14f244c5fb3409e7c14eeebaf6ac963425910f'
        'encoder.int8.onnx.data' = '3d54dd04646c15677bd2844a84df3770b12cc1ce183481f7b6e0def31c92114a'
    }
    foreach ($name in $modelFiles.Keys) {
        if ($ready -and $name -like 'encoder.*') { continue }
        Get-VerifiedAsset "$modelDir\$name" "$base/$name" $modelFiles[$name]
    }
} elseif (!$Tiny) {
    $modelDir='models\moonshine-small-streaming-en'
    New-Item -ItemType Directory -Path $modelDir -Force | Out-Null
    $base='https://download.moonshine.ai/model/small-streaming-en/quantized_26_11_02'
    $modelFiles=@{
        'adapter.ort' = '100D4806A3BA19B739FA9AE5C952E4D5267983090EEA4A085E08D3E0BFD6875B'
        'cross_kv.ort' = 'AA0ED033B7065EF744C36DCE00228C708B43F2F2410E8EC782A960105C8595F7'
        'decoder_kv.ort' = 'E4FAE3869851B861177B5E1619C77EC9262365B2747EC322298D11753E88B38D'
        'encoder.ort' = 'F61486DC7B017CEE99196366DCC977A173F45F2F387B0B7977695D0F0565D234'
        'frontend.model.ort' = '4A8D5EF7E99A5E3011DBF09FFAC4176056587F2AEC20F885D606B9F55FBED408'
        'frontend.weights.ort' = '5379F3DFEBE849C6CBACF84F0AA7441956F9572EFE1720D44AA267E7DFF93056'
        'streaming_config.json' = '26F02B6AFB22D60871A5EFD85C3D38E569CC0DDB6C5EB6E93D3260152AE8A47A'
        'tokenizer.bin' = '6884B35FD6377D4C4D32336A0BC152F36B64D1E45B6503683CDC238250A8472D'
    }
    foreach ($name in $modelFiles.Keys) {
        Get-VerifiedAsset "$modelDir\$name" "$base/$name" $modelFiles[$name]
    }
}

# Use only the Windows x64 DLLs and license from the official 0.1.6 wheel.
# Python and pip are never launched.
$wheel = 'build\voice.whl'
$assets = @{
    'moonshine_voice/onnxruntime.dll' = 'onnxruntime.dll'
    'moonshine_voice-0.1.6.dist-info/licenses/LICENSE' = 'LICENSE-Moonshine.txt'
}
if (!$Parakeet) { $assets['moonshine_voice/moonshine.dll']='moonshine.dll' }
if (@($assets.Values | Where-Object { !(Test-Path -LiteralPath "runtime\$_") }).Count) {
    Get-VerifiedAsset $wheel 'https://files.pythonhosted.org/packages/7f/07/aafde753e2819bc5dca333b45a90f3dad475a41da2c97ddd60ccc6e37479/moonshine_voice-0.1.6-py3-none-win_amd64.whl' '29a54f9249d41735db62b1f97272905cf114554f293c166f0f4f81655a4a2cfc'
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [System.IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $wheel).Path)
    try {
        foreach ($entry in $assets.Keys) {
            $path = Join-Path "$PSScriptRoot\runtime" $assets[$entry]
            [System.IO.Compression.ZipFileExtensions]::ExtractToFile($archive.GetEntry($entry),$path,$true)
        }
    } finally { $archive.Dispose() }
    Remove-Item -LiteralPath 'build\voice.whl'
}
if (!$Parakeet) {
    $header = 'build\moonshine-c-api.h'
    Get-VerifiedAsset $header 'https://raw.githubusercontent.com/moonshine-ai/moonshine/d8d8fa29d05ca67441a7719e70099f9f48917a93/core/moonshine-c-api.h' 'E24C1006B65A9ED7FD8AD801AF644105A120342196A884F52EBBFB0D30071867'
    # The upstream header marks its API for export. We load it dynamically.
    $api = [IO.File]::ReadAllText((Resolve-Path -LiteralPath $header).Path)
    [IO.File]::WriteAllText("$PSScriptRoot\build\api.h", $api.Replace('__declspec(dllexport)',''))
}

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$install = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$install) { throw 'Install Visual Studio Build Tools with Desktop development with C++.' }
$vcvars = Join-Path $install 'VC\Auxiliary\Build\vcvars64.bat'
if ($Parakeet -and !(Test-PreparedEncoder)) {
    $prepare = 'call "' + $vcvars + '" >nul && cl /nologo /std:c++17 /utf-8 /EHsc /W4 /O2 /MT /Ibuild /Fo:build\prepare.obj /Fe:build\prepare.exe src\prepare.cpp'
    cmd.exe /d /c $prepare
    if ($LASTEXITCODE) { throw 'Parakeet preparation tool build failed' }
    & '.\build\prepare.exe'
    if ($LASTEXITCODE -or !(Test-PreparedEncoder)) { throw 'Parakeet graph preparation failed' }
}
$out = if ($Lite) { 'Dictate-lite.exe' } elseif ($FastDesktop) { 'Dictate-fast.exe' } elseif ($Stage) { 'Dictate-stage.exe' } else { 'Dictate.exe' }
$command = 'call "' + $vcvars + '" >nul && cl /nologo /std:c++17 /utf-8 /EHsc /W4 /O2 /MT /Ibuild /Fo:build\dictate.obj /Fe:' + $out + ' src\dictate.cpp winmm.lib user32.lib psapi.lib gdi32.lib shell32.lib ole32.lib oleaut32.lib /link /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup'
if ($Tiny) { $command=$command.Replace('/std:c++17','/std:c++17 /DDICTATE_TINY') }
if ($Parakeet) { $command=$command.Replace('/std:c++17','/std:c++17 /DDICTATE_PARAKEET') }
if ($FastDesktop -or $Lite -or ($Parakeet -and !$Stage)) { $command=$command.Replace('/std:c++17','/std:c++17 /DDICTATE_FAST_DESKTOP') }
if ($Lite) { $command=$command.Replace('/std:c++17','/std:c++17 /DDICTATE_LITE') }
cmd.exe /d /c $command
if ($LASTEXITCODE) { throw 'C++ build failed' }
if ($Test) {
    $testCommand = $command.Replace('build\dictate.obj','build\direct.obj').Replace("/Fe:$out",'/Fe:build\direct.exe').Replace('src\dictate.cpp','tests\direct.cpp').Replace('/SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup','/SUBSYSTEM:CONSOLE')
    cmd.exe /d /c $testCommand
    if ($LASTEXITCODE) { throw 'Test build failed' }
    & '.\build\direct.exe' "$PSScriptRoot\$out"
    if ($LASTEXITCODE) { throw 'Direct insertion tests failed' }
    & '.\tests\smoke.ps1' -Stage:$Stage -FastDesktop:$FastDesktop -Lite:$Lite
}
