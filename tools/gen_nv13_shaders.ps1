param([Parameter(Mandatory)][string]$OutDir)

$ErrorActionPreference = 'Stop'
$fxc = (Get-Command fxc.exe).Source
$sources = Join-Path $PSScriptRoot '..\src\gfx\nv13'
$shaders = [ordered]@{
    LinearizeDepth = 'ps_5_0'
    LinearizeDepthMs = 'ps_5_0'
    Performance = 'ps_5_0'
    HighNormals = 'ps_5_0'
    HighDepthAtlas = 'ps_5_0'
    HighCoarse = 'ps_5_0'
    HighReinterleave = 'ps_5_0'
    FilterX = 'ps_5_0'
    FilterY = 'ps_5_0'
    Fullscreen = 'vs_5_0'
    FilterXTiled = 'cs_5_0'
    FilterXHighTiled = 'cs_5_0'
}

$header = [System.Text.StringBuilder]::new()
[void]$header.AppendLine('#pragma once').AppendLine('namespace mc::gfx::nv13 {')
foreach ($shader in $shaders.GetEnumerator()) {
    $source = Join-Path $sources ($shader.Key + '.hlsl')
    $object = Join-Path $OutDir ($shader.Key + '.cso')
    & $fxc /nologo /WX /T $shader.Value /E main /Fo $object $source
    if ($LASTEXITCODE -ne 0) { throw "Could not compile $source" }

    [void]$header.AppendLine("inline constexpr unsigned char k$($shader.Key)[] = {")
    $bytes = [System.IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $object).Path)
    for ($i = 0; $i -lt $bytes.Length; $i++) {
        [void]$header.Append(('0x{0:x2},' -f $bytes[$i]))
        if (($i + 1) % 16 -eq 0) { [void]$header.AppendLine() }
    }
    [void]$header.AppendLine().AppendLine('};')
}
[void]$header.AppendLine('}')
Set-Content -LiteralPath (Join-Path $OutDir 'nv13_shaders.h') -Value $header.ToString() -Encoding ascii
