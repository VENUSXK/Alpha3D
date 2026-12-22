param(
    [switch]$Force
)

$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
$srcRoot  = Join-Path $repoRoot "shaders"
$commDir  = Join-Path $srcRoot  "common"
$outRoot  = Join-Path $repoRoot "generated\shaders"

if (-not (Test-Path $srcRoot)) {
    Write-Host "[Slang] No shaders directory yet; skipping."
    exit 0
}

# Locate slangc executable
$slangcCmd = Get-Command slangc -ErrorAction SilentlyContinue
if ($slangcCmd) {
    $slangc = $slangcCmd.Source
} elseif ($env:VULKAN_SDK -and (Test-Path (Join-Path $env:VULKAN_SDK "Bin\slangc.exe"))) {
    $slangc = Join-Path $env:VULKAN_SDK "Bin\slangc.exe"
} elseif (Test-Path "C:\Program Files\VulkanSDK\Bin\slangc.exe") {
    $slangc = "C:\Program Files\VulkanSDK\Bin\slangc.exe"
} else {
    Write-Error "[Slang] slangc.exe not found in PATH or VulkanSDK! Please install Vulkan SDK 1.3.296+ / 1.4+."
    exit 1
}

New-Item -ItemType Directory -Force -Path $outRoot | Out-Null

$slangVersion = (cmd /c """$slangc"" -v 2>&1" | Out-String).Trim()
$versionStampPath = Join-Path $outRoot "slang_toolchain.txt"
$needForceFromToolchain = $false
if (-not (Test-Path $versionStampPath)) {
    $needForceFromToolchain = $true
} else {
    $prevVersion = (Get-Content $versionStampPath -Raw).Trim()
    if ($prevVersion -ne $slangVersion) {
        $needForceFromToolchain = $true
    }
}

# Track newest timestamp among shared modules/headers in shaders/common/
$latestCommonTime = [datetime]::MinValue
if (Test-Path $commDir) {
    Get-ChildItem -Path $commDir -Recurse -File | ForEach-Object {
        if ($_.LastWriteTimeUtc -gt $latestCommonTime) {
            $latestCommonTime = $_.LastWriteTimeUtc
        }
    }
}

$shaderFiles = Get-ChildItem -Path $srcRoot -Recurse -Filter "*.slang" | Where-Object {
    -not $_.FullName.StartsWith($commDir, [System.StringComparison]::OrdinalIgnoreCase)
}

$compiledCount = 0
$skippedCount  = 0

foreach ($file in $shaderFiles) {
    $relPath = $file.FullName.Substring($srcRoot.Length).TrimStart('\', '/')
    $relBase = [System.IO.Path]::ChangeExtension($relPath, $null).TrimEnd('.')
    $outBase = Join-Path $outRoot $relBase
    $outDir  = Split-Path -Parent $outBase
    New-Item -ItemType Directory -Force -Path $outDir | Out-Null

    $vertSpv  = "$outBase.vert.spv"
    $fragSpv  = "$outBase.frag.spv"
    $vertJson = "$outBase.vert.json"
    $fragJson = "$outBase.frag.json"
    $vertGlsl = "$outBase.vert.glsl"
    $fragGlsl = "$outBase.frag.glsl"

    $outputs = @($vertSpv, $fragSpv, $vertJson, $fragJson, $vertGlsl, $fragGlsl)
    $srcTime = $file.LastWriteTimeUtc
    if ($latestCommonTime -gt $srcTime) { $srcTime = $latestCommonTime }

    $upToDate = (-not $Force) -and (-not $needForceFromToolchain)
    if ($upToDate) {
        foreach ($outFile in $outputs) {
            if (-not (Test-Path $outFile) -or ((Get-Item $outFile).LastWriteTimeUtc -lt $srcTime)) {
                $upToDate = $false
                break
            }
        }
    }

    if ($upToDate) {
        $skippedCount++
        continue
    }

    # 1) Vulkan 1.4 Target: SPIR-V 1.5 + Reflection JSON (SIGGRAPH 2026 slide 50)
    & $slangc $file.FullName -I $commDir -I $srcRoot `
        -entry vertexMain -stage vertex `
        -target spirv -profile spirv_1_5 -matrix-layout-column-major `
        -reflection-json $vertJson -o $vertSpv
    if ($LASTEXITCODE -ne 0) { throw "[Slang] Failed compiling SPIR-V vertexMain: $relPath" }

    & $slangc $file.FullName -I $commDir -I $srcRoot `
        -entry fragmentMain -stage fragment `
        -target spirv -profile spirv_1_5 -matrix-layout-column-major `
        -reflection-json $fragJson -o $fragSpv
    if ($LASTEXITCODE -ne 0) { throw "[Slang] Failed compiling SPIR-V fragmentMain: $relPath" }

    # 2) OpenGL 4.6 Target: GLSL 460 (with TARGET_OPENGL=1 mapping PushConstants to UBO slot 0 & flat bindings)
    & $slangc $file.FullName -I $commDir -I $srcRoot -DTARGET_OPENGL=1 `
        -entry vertexMain -stage vertex `
        -target glsl -profile glsl_460 -matrix-layout-column-major `
        -o $vertGlsl
    if ($LASTEXITCODE -ne 0) { throw "[Slang] Failed compiling GLSL vertexMain: $relPath" }

    & $slangc $file.FullName -I $commDir -I $srcRoot -DTARGET_OPENGL=1 `
        -entry fragmentMain -stage fragment `
        -target glsl -profile glsl_460 -matrix-layout-column-major `
        -o $fragGlsl
    if ($LASTEXITCODE -ne 0) { throw "[Slang] Failed compiling GLSL fragmentMain: $relPath" }

    # Adapt Vulkan-GLSL built-in identifiers, descriptor-set qualifiers, and explicit UBO row_major
    # (NVIDIA OpenGL GLSL ignores file-scope `layout(row_major) uniform;` for matrices inside nested structs)
    foreach ($glslFile in @($vertGlsl, $fragGlsl)) {
        $raw = Get-Content -Path $glslFile -Raw
        $fixed = $raw -replace '\bgl_VertexIndex\b', 'gl_VertexID' `
                      -replace '\bgl_InstanceIndex\b', 'gl_InstanceID' `
                      -replace '#extension\s+GL_EXT_control_flow_attributes\s*:\s*require\s*\r?\n?', '' `
                      -replace '\[\[(?:dont_)?unroll\]\]\s*', '' `
                      -replace ',\s*set\s*=\s*\d+', ''
        if ($fixed -match 'layout\(row_major\) uniform;') {
            $fixed = $fixed -replace 'layout\(std140\) uniform ', 'layout(std140, row_major) uniform '
        }
        if ($fixed -ne $raw) {
            [System.IO.File]::WriteAllText($glslFile, $fixed, (New-Object System.Text.UTF8Encoding($false)))
        }
    }

    $compiledCount++
    Write-Host "[Slang] Compiled $relPath -> SPIR-V 1.5 + GLSL 460 + Reflection JSON"
}

[System.IO.File]::WriteAllText($versionStampPath, $slangVersion, (New-Object System.Text.UTF8Encoding($false)))
if ($compiledCount -gt 0 -or $Force) {
    Write-Host "[Slang] Toolchain $slangVersion : $compiledCount compiled, $skippedCount up-to-date."
}
