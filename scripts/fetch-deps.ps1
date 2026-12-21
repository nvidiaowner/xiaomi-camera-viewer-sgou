<#
.SYNOPSIS
    Downloads the third-party dependencies that are not vendored into the repo.

.DESCRIPTION
    Fetches Dear ImGui (source), nlohmann/json (single header), ProggyVector
    (the UI font) and a prebuilt LGPL shared FFmpeg (headers + import libs +
    runtime DLLs) into third_party/.

    FFmpeg is taken as a prebuilt binary rather than built from source because
    building it under MSVC needs an MSYS2 shell and takes the better part of an
    hour; the BtbN LGPL shared builds already ship MSVC-compatible .lib files.

    Re-running is cheap: anything already present is skipped unless -Force.
#>
[CmdletBinding()]
param(
    [switch]$Force,

    [ValidateSet('x64', 'arm64')]
    [string]$Architecture = 'x64'
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$RepoRoot = Split-Path -Parent $PSScriptRoot
$ThirdParty = Join-Path $RepoRoot 'third_party'

# Pinned versions. Bump deliberately, not automatically.
#
# Pinned by content, not just by name: a signed release has to be reproducible
# from its source commit, and both a git tag and a GitHub release asset can be
# replaced after the fact. BtbN's "latest" release in particular is rewritten
# nightly, so the same commit built a week apart used to link a different FFmpeg.
# Every download is therefore checked against a hash recorded here, and the
# resolved ImGui commit against the one the tag pointed at when it was pinned.
# The docking branch, not master: multi-viewport support lives only there, and it
# is what lets the help and log windows be dragged out of the main window and
# become windows of their own. Same release as the master tag of the same name.
$ImGuiTag = 'v1.93.0-docking'
$ImGuiCommit = 'b916186e66aa3c02b72c6ca17455516512ed8049'

$JsonTag = 'v3.12.0'
$JsonSha256 = 'AAF127C04CB31C406E5B04A63F1AE89369FCCDE6D8FA7CDDA1ED4F32DFC5DE63'

$ProggyVectorUrl = 'https://raw.githubusercontent.com/bluescan/proggyfonts/139ec08a38096161291792313ef5803fc4f0e37b/ProggyVector/ProggyVector-Regular.ttf'
$ProggyVectorSha256 = 'DAE80A9B9BB23A37F60465DD93DE9365A8DDD43300ADC304D96F91CE54C28DD5'

$FFmpegRelease = 'autobuild-2026-12-20-12-53'
$FFmpegAsset = if ($Architecture -eq 'x64') {
    'ffmpeg-n9.1-55-g7b14643730-win64-lgpl-shared-9.1.zip'
} else {
    'ffmpeg-n9.1-55-g7b14643730-winarm64-lgpl-shared-9.1.zip'
}
$FFmpegSha256 = if ($Architecture -eq 'x64') {
    '8074CE9227BB7AED484DC2ACBA3973FCDDAB4FB37A7592FACC4600ECAE1F691B'
} else {
    'C9B9A3C41B6D32905C94E06B3CDF970EA2542ABFBC4906EEEF22613B55707C4F'
}
$FFmpegUrl = "https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/download/$FFmpegRelease/$FFmpegAsset"

$OnnxRuntimeVersion = '1.32.0'
$OnnxRuntimeAsset = "onnxruntime-win-$Architecture-$OnnxRuntimeVersion.zip"
$OnnxRuntimeSha256 = if ($Architecture -eq 'x64') {
    'AAA1D04FCF86BD31E84B90BC0CBDE80E632BD0720DCC5D8BA05C4FE45C09D127'
} else {
    '5EACF4EB3BEE0CC99E280DDEF563C90C561DE61B1E08809FE648922326E3CE50'
}
$OnnxRuntimeUrl = "https://github.com/microsoft/onnxruntime/releases/download/v$OnnxRuntimeVersion/$OnnxRuntimeAsset"

$PoseModelUrl = 'https://huggingface.co/unileon-robotics/YOLO11-ONNX/resolve/0e2a3f195ae62a25bc038ee9665b8e4ac5b98793/yolo11n-pose.onnx'
$PoseModelSha256 = '84159992482A6011CEA95F352180CDEF6088808C11872A823E2F2A868A31D0B9'

New-Item -ItemType Directory -Force -Path $ThirdParty | Out-Null

function Write-Step($Message) {
    Write-Host "==> $Message" -ForegroundColor Cyan
}

function Assert-Sha256($Path, $Expected) {
    $actual = (Get-FileHash $Path -Algorithm SHA256).Hash
    if ($actual -ne $Expected) {
        throw "$(Split-Path -Leaf $Path) does not match its pinned hash.`n" +
              "  expected $Expected`n" +
              "  actual   $actual`n" +
              "Either the download was corrupted or the upstream asset was replaced. " +
              "Do not build a release from it until you know which."
    }
}

# --- Dear ImGui -------------------------------------------------------------
$ImGuiDir = Join-Path $ThirdParty 'imgui'
if ($Force -and (Test-Path $ImGuiDir)) {
    Remove-Item -Recurse -Force $ImGuiDir
}
if (Test-Path (Join-Path $ImGuiDir 'imgui.h')) {
    Write-Step "Dear ImGui already present, skipping"
} else {
    Write-Step "Cloning Dear ImGui $ImGuiTag"
    git clone --depth 1 --branch $ImGuiTag https://github.com/ocornut/imgui.git $ImGuiDir
    if ($LASTEXITCODE -ne 0) { throw "git clone of imgui failed" }

    $head = (git -C $ImGuiDir rev-parse HEAD).Trim()
    if ($head -ne $ImGuiCommit) {
        throw "Dear ImGui $ImGuiTag now points at $head, not the pinned $ImGuiCommit."
    }
}

# --- nlohmann/json ----------------------------------------------------------
$JsonDir = Join-Path $ThirdParty 'nlohmann'
$JsonHeader = Join-Path $JsonDir 'json.hpp'
if ($Force -and (Test-Path $JsonHeader)) {
    Remove-Item -Force $JsonHeader
}
if (Test-Path $JsonHeader) {
    Write-Step "nlohmann/json already present, skipping"
} else {
    Write-Step "Downloading nlohmann/json $JsonTag"
    New-Item -ItemType Directory -Force -Path $JsonDir | Out-Null
    Invoke-WebRequest "https://github.com/nlohmann/json/releases/download/$JsonTag/json.hpp" -OutFile $JsonHeader
    Assert-Sha256 $JsonHeader $JsonSha256
}

# --- ProggyVector ----------------------------------------------------------
$ProggyVectorDir = Join-Path $ThirdParty 'proggyvector'
$ProggyVectorFont = Join-Path $ProggyVectorDir 'ProggyVector-Regular.ttf'
if ($Force -and (Test-Path $ProggyVectorFont)) {
    Remove-Item -Force $ProggyVectorFont
}
if (Test-Path $ProggyVectorFont) {
    Write-Step "ProggyVector already present, skipping"
} else {
    Write-Step "Downloading ProggyVector UI font"
    New-Item -ItemType Directory -Force -Path $ProggyVectorDir | Out-Null
    Invoke-WebRequest $ProggyVectorUrl -OutFile $ProggyVectorFont
    Assert-Sha256 $ProggyVectorFont $ProggyVectorSha256
}

# --- FFmpeg -----------------------------------------------------------------
$FFmpegDir = Join-Path $ThirdParty "ffmpeg\$Architecture"
if ($Force -and (Test-Path $FFmpegDir)) {
    Remove-Item -Recurse -Force $FFmpegDir
}
if (Test-Path (Join-Path $FFmpegDir 'include\libavcodec\avcodec.h')) {
    Write-Step "FFmpeg already present, skipping"
} else {
    Write-Step "Downloading FFmpeg $Architecture ($FFmpegAsset, about 70 MB)"
    $zip = Join-Path $env:TEMP $FFmpegAsset
    Invoke-WebRequest $FFmpegUrl -OutFile $zip
    Assert-Sha256 $zip $FFmpegSha256

    Write-Step "Extracting FFmpeg"
    $staging = Join-Path $env:TEMP 'ffmpeg-staging'
    if (Test-Path $staging) { Remove-Item -Recurse -Force $staging }
    Expand-Archive $zip -DestinationPath $staging -Force

    # The archive has a single versioned top-level directory; flatten it.
    $inner = Get-ChildItem $staging -Directory | Select-Object -First 1
    if (-not $inner) { throw "unexpected FFmpeg archive layout" }
    New-Item -ItemType Directory -Force -Path $FFmpegDir | Out-Null
    foreach ($sub in @('include', 'lib', 'bin')) {
        $src = Join-Path $inner.FullName $sub
        if (Test-Path $src) {
            Copy-Item $src -Destination $FFmpegDir -Recurse -Force
        }
    }

    Remove-Item -Recurse -Force $staging
    Remove-Item -Force $zip
}

# --- ONNX Runtime (C API + DLL) --------------------------------------------
$OnnxDir = Join-Path $ThirdParty "onnxruntime\$Architecture"
if ($Force -and (Test-Path $OnnxDir)) {
    Remove-Item -Recurse -Force $OnnxDir
}
if ((Test-Path (Join-Path $OnnxDir 'include\onnxruntime_c_api.h')) -and
    (Test-Path (Join-Path $OnnxDir 'lib\onnxruntime.dll'))) {
    Write-Step "ONNX Runtime already present, skipping"
} else {
    Write-Step "Downloading ONNX Runtime $OnnxRuntimeVersion ($Architecture)"
    $zip = Join-Path $env:TEMP $OnnxRuntimeAsset
    Invoke-WebRequest $OnnxRuntimeUrl -OutFile $zip
    Assert-Sha256 $zip $OnnxRuntimeSha256

    Write-Step "Extracting ONNX Runtime"
    $staging = Join-Path $env:TEMP "onnxruntime-staging-$Architecture"
    if (Test-Path $staging) { Remove-Item -Recurse -Force $staging }
    Expand-Archive $zip -DestinationPath $staging -Force

    $inner = Get-ChildItem $staging -Directory | Select-Object -First 1
    if (-not $inner) { throw "unexpected ONNX Runtime archive layout" }
    New-Item -ItemType Directory -Force -Path $OnnxDir | Out-Null
    foreach ($sub in @('include', 'lib')) {
        $src = Join-Path $inner.FullName $sub
        if (Test-Path $src) {
            Copy-Item $src -Destination $OnnxDir -Recurse -Force
        }
    }
    foreach ($doc in @('LICENSE', 'ThirdPartyNotices.txt')) {
        $src = Join-Path $inner.FullName $doc
        if (Test-Path $src) { Copy-Item $src -Destination $OnnxDir -Force }
    }

    Remove-Item -Recurse -Force $staging
    Remove-Item -Force $zip
}

# --- YOLO11n-Pose ONNX model (Elder Care person + pose verifier) ------------
$ModelsDir = Join-Path $ThirdParty 'models'
$PoseModelFile = Join-Path $ModelsDir 'yolo11n-pose.onnx'
if ($Force -and (Test-Path $PoseModelFile)) {
    Remove-Item -Force $PoseModelFile
}
if (Test-Path $PoseModelFile) {
    Write-Step "YOLO11n-Pose ONNX model already present, skipping"
} else {
    Write-Step "Downloading YOLO11n-Pose ONNX model (11 MB)"
    New-Item -ItemType Directory -Force -Path $ModelsDir | Out-Null
    Invoke-WebRequest $PoseModelUrl -OutFile $PoseModelFile
    Assert-Sha256 $PoseModelFile $PoseModelSha256
}

Write-Step "Dependencies ready under $ThirdParty"
