# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
# Local ModernCore verification, regression test & FPS benchmark pipeline.
param(
    [string]$Mode = "full"
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
Set-Location $RepoRoot

$BaselinePath = Join-Path $RepoRoot "build\bench_baseline.json"
$AnalyzeLog   = Join-Path $RepoRoot "build\static_analysis.log"
$LocLimit     = 1500

function Find-VsDir {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $d = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($d -and (Test-Path "$d\VC\Auxiliary\Build\vcvars32.bat")) { return $d }
    }
    foreach ($cand in @(
        "C:\Program Files\Microsoft Visual Studio\2022\Enterprise",
        "C:\Program Files\Microsoft Visual Studio\2022\Professional",
        "C:\Program Files\Microsoft Visual Studio\2022\Community",
        "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools"
    )) {
        if (Test-Path "$cand\VC\Auxiliary\Build\vcvars32.bat") { return $cand }
    }
    throw "Visual Studio 2022 C++ x86 tools not found."
}

function Run-InVs32([string]$BatBody) {
    $vsDir = Find-VsDir
    $tmp = Join-Path $env:TEMP ("mc_pipe_" + [guid]::NewGuid().ToString("N") + ".cmd")
    $content = "@echo off`r`ncall `"$vsDir\VC\Auxiliary\Build\vcvars32.bat`" >nul || exit /b 1`r`ncd /d `"$RepoRoot`"`r`n$BatBody`r`n"
    Set-Content -Path $tmp -Value $content -Encoding ASCII
    try {
        & cmd.exe /c $tmp | Out-Host
        return $LASTEXITCODE
    } finally {
        Remove-Item -Force -ErrorAction SilentlyContinue $tmp
    }
}

function Step-Banner([string]$Title) {
    Write-Host ""
    Write-Host "======================================================================" -ForegroundColor Cyan
    Write-Host "  $Title" -ForegroundColor Cyan
    Write-Host "======================================================================" -ForegroundColor Cyan
}

function Gate-Loc {
    Step-Banner "[GATE 1] HYGIENE & FILE SIZE LIMIT (<= $LocLimit LOC)"
    $files = Get-ChildItem -Path "src" -Recurse -File
    $over = @()
    $maxLoc = 0
    $maxFile = ""
    foreach ($f in $files) {
        $n = (Get-Content -Path $f.FullName).Count
        if ($n -gt $maxLoc) { $maxLoc = $n; $maxFile = $f.FullName.Substring($RepoRoot.Length + 1) }
        if ($n -gt $LocLimit) {
            $over += "$($f.FullName.Substring($RepoRoot.Length + 1)): $n lines (limit $LocLimit)"
        }
    }
    if ($over.Count -gt 0) {
        $over | ForEach-Object { Write-Host "  [FAIL] $_" -ForegroundColor Red }
        exit 1
    }
    Write-Host "  [PASS] $($files.Count) files in src/ OK (largest: $maxFile = $maxLoc LOC)" -ForegroundColor Green
}

function Gate-Build {
    Step-Banner "[GATE 2] FULL RELEASE & OFFLINE BUILD (build.bat, MSVC x86 /W4 /WX)"
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $rc = Run-InVs32 "call build.bat || exit /b 1`r`ncall build.bat offline || exit /b 1"
    $sw.Stop()
    if ($rc -ne 0) {
        Write-Host "  [FAIL] build.bat exited with code $rc" -ForegroundColor Red
        exit $rc
    }
    $asi = Join-Path $RepoRoot "build\ModernCore(tg @softik_inquisitor).asi"
    $asiOff = Join-Path $RepoRoot "build\offline\ModernCore(tg @softik_inquisitor).asi"
    $sha = (Get-FileHash $asi -Algorithm SHA256).Hash.ToLowerInvariant().Substring(0, 16)
    $kb  = [Math]::Round((Get-Item $asi).Length / 1024.0, 1)
    $kbOff = [Math]::Round((Get-Item $asiOff).Length / 1024.0, 1)
    Write-Host ("  [PASS] Release + Offline green in {0:N1}s | {1} KB (offline {2} KB) | sha256={3}..." -f $sw.Elapsed.TotalSeconds, $kb, $kbOff, $sha) -ForegroundColor Green
}

function Get-Vs32Env {
    $vsDir = Find-VsDir
    $tmp = Join-Path $env:TEMP ("mc_vsenv_" + [guid]::NewGuid().ToString("N") + ".cmd")
    $content = "@echo off`r`ncall `"$vsDir\VC\Auxiliary\Build\vcvars32.bat`" >nul || exit /b 1`r`nset`r`n"
    Set-Content -Path $tmp -Value $content -Encoding ASCII
    try {
        $lines = & cmd.exe /c $tmp
        if ($LASTEXITCODE -ne 0) { throw "vcvars32.bat failed (exit=$LASTEXITCODE)" }
        $envMap = @{}
        foreach ($line in $lines) {
            $idx = $line.IndexOf('=')
            if ($idx -gt 0) {
                $envMap[$line.Substring(0, $idx)] = $line.Substring($idx + 1)
            }
        }
        return $envMap
    } finally {
        Remove-Item -Force -ErrorAction SilentlyContinue $tmp
    }
}

function Gate-Tests {
    Step-Banner "[GATE 3] REGRESSION & GPU TEST SUITE (tests\*.cpp)"
    $tests = Get-ChildItem -Path "tests\*.cpp" | Sort-Object Name
    if ($tests.Count -eq 0) {
        Write-Host "  [WARN] No tests found in tests\" -ForegroundColor Yellow
        return
    }
    $testDir = Join-Path $RepoRoot "build\tests"
    $null = New-Item -ItemType Directory -Path $testDir -Force

    # Embed asInvoker + Win10/11 supportedOS manifest so Windows PCA never pops up
    # Installer Detection dialogs on tests with "install" in their filename.
    $manifestPath = Join-Path $testDir "test_asinvoker.manifest"
    $manifestXml = @'
<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3">
    <security>
      <requestedPrivileges>
        <requestedExecutionLevel level="asInvoker" uiAccess="false"/>
      </requestedPrivileges>
    </security>
  </trustInfo>
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">
    <application>
      <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/>
    </application>
  </compatibility>
</assembly>
'@
    Set-Content -LiteralPath $manifestPath -Value $manifestXml -Encoding UTF8

    $sw = [Diagnostics.Stopwatch]::StartNew()

    # Phase 0: Build a non-/GL moderncore_test.lib so linking 50+ tests skips 50x redundant LTCG codegen
    # (ModernCore.asi itself stays 100% /GL /LTCG from Gate-Build).
    $useNonGlLib = $false
    $rspSrc = Join-Path $RepoRoot "build\compile_sources.rsp"
    $idHdr  = Join-Path $RepoRoot "build\build_identity.h"
    if ((Test-Path -LiteralPath $rspSrc) -and (Test-Path -LiteralPath $idHdr)) {
        Write-Host "  [TESTS] Building non-LTCG moderncore_test.lib (cl /MP)..." -ForegroundColor Gray
        $swLib = [Diagnostics.Stopwatch]::StartNew()
        $preFlag = if (Test-Path -LiteralPath (Join-Path $RepoRoot "build\precompiled_shaders.h")) { "/DMC_HAS_PRECOMPILED_SHADERS" } else { "" }
        $libBat = @"
if not exist build\obj_test mkdir build\obj_test
if exist build\obj_test\*.obj del /q build\obj_test\*.obj
cl /nologo /MP /c /O2 /Gw /arch:SSE2 /MT /GR- /EHs-c- /W4 /WX /std:c++20 /utf-8 /DNDEBUG /DNOMINMAX $preFlag /FI"$idHdr" /Isrc /Ibuild /Fo"build\obj_test\\" @"build\compile_sources.rsp" >nul || exit /b 1
lib /nologo /out:"build\obj\moderncore_test.lib" "build\obj_test\*.obj" || exit /b 1
"@
        $rcLib = Run-InVs32 $libBat
        $swLib.Stop()
        if ($rcLib -ne 0) {
            Write-Host "  [FAIL] Test library build failed (exit=$rcLib)" -ForegroundColor Red
            exit $rcLib
        }
        $useNonGlLib = $true
        Write-Host ("  [TESTS] Built non-LTCG test lib in {0:N1}s" -f $swLib.Elapsed.TotalSeconds) -ForegroundColor Gray
    }

    # Phase 1: Compile all test TUs in one parallel /MP compiler invocation.
    $rspPath = Join-Path $testDir "test_sources.rsp"
    $rspLines = $tests | ForEach-Object { "`"tests\$($_.Name)`"" }
    Set-Content -LiteralPath $rspPath -Value $rspLines -Encoding ASCII
    Write-Host ("  [TESTS] Compiling {0} test units in parallel (cl /MP)..." -f $tests.Count) -ForegroundColor Gray
    $swCompile = [Diagnostics.Stopwatch]::StartNew()
    $rc = Run-InVs32 "cl /nologo /MP /c /std:c++20 /EHsc /O2 /W4 /WX /utf-8 /DNOMINMAX /Isrc /Ibuild /Fo`"build\tests\\`" @`"build\tests\test_sources.rsp`""
    $swCompile.Stop()
    if ($rc -ne 0) {
        Write-Host "  [FAIL] Test compilation failed (exit=$rc)" -ForegroundColor Red
        exit $rc
    }
    Write-Host ("  [TESTS] Compiled {0} units in {1:N1}s" -f $tests.Count, $swCompile.Elapsed.TotalSeconds) -ForegroundColor Gray

    # Phase 2: Link all test executables in parallel across CPU workers.
    $vsEnv = Get-Vs32Env
    $linkExe = ($vsEnv["PATH"] -split ';' | Where-Object { $_ -and (Test-Path (Join-Path $_ "link.exe")) } | Select-Object -First 1)
    if (-not $linkExe) { throw "link.exe not found in vcvars32 PATH." }
    $linkExe = Join-Path $linkExe "link.exe"
    $linkWorkers = [Math]::Max(2, [Math]::Min([Environment]::ProcessorCount, 16))
    Write-Host ("  [TESTS] Linking {0} executables ({1} workers)..." -f $tests.Count, $linkWorkers) -ForegroundColor Gray
    $swLink = [Diagnostics.Stopwatch]::StartNew()
    $pool = [RunspaceFactory]::CreateRunspacePool(1, $linkWorkers)
    $pool.Open()
    $linkJobs = @()
    $linkScript = {
        param($RepoRoot, $LinkExe, $Name, $UseLtcg, $ManifestPath, $VsEnv)
        $psi = New-Object Diagnostics.ProcessStartInfo
        $psi.FileName = $LinkExe
        $ltcgArg = if ($UseLtcg) { "/LTCG" } else { "" }
        $psi.Arguments = "/nologo /INCREMENTAL:NO $ltcgArg /MANIFEST:EMBED /MANIFESTINPUT:`"$ManifestPath`" /OUT:`"build\tests\$Name.exe`" `"build\tests\$Name.obj`""
        $psi.WorkingDirectory = $RepoRoot
        $psi.UseShellExecute = $false
        $psi.RedirectStandardOutput = $true
        $psi.RedirectStandardError = $true
        $psi.CreateNoWindow = $true
        foreach ($kv in $VsEnv.GetEnumerator()) {
            $psi.EnvironmentVariables[$kv.Key] = $kv.Value
        }
        $p = [Diagnostics.Process]::Start($psi)
        $errTask = $p.StandardError.ReadToEndAsync()
        $out = $p.StandardOutput.ReadToEnd()
        $err = $errTask.GetAwaiter().GetResult()
        $p.WaitForExit()
        [PSCustomObject]@{ Name = $Name; ExitCode = $p.ExitCode; Output = ($out + $err).Trim() }
    }
    try {
        foreach ($t in $tests) {
            $name = $t.BaseName
            $useLtcg = (-not $useNonGlLib) -and [IO.File]::ReadAllText($t.FullName).Contains("moderncore_test.lib")
            $ps = [PowerShell]::Create()
            $ps.RunspacePool = $pool
            $null = $ps.AddScript($linkScript).AddArgument($RepoRoot).AddArgument($linkExe).AddArgument($name).AddArgument($useLtcg).AddArgument($manifestPath).AddArgument($vsEnv)
            $linkJobs += [PSCustomObject]@{ Name = $name; PS = $ps; Handle = $ps.BeginInvoke() }
        }
        $linkFailed = @()
        foreach ($j in $linkJobs) {
            $res = $j.PS.EndInvoke($j.Handle)[0]
            $j.PS.Dispose()
            if ($res.ExitCode -ne 0) {
                $linkFailed += $res
            }
        }
    } finally {
        $pool.Close()
        $pool.Dispose()
    }
    $swLink.Stop()
    if ($linkFailed.Count -gt 0) {
        foreach ($f in $linkFailed) {
            Write-Host "  [FAIL] Link failed: $($f.Name) (exit=$($f.ExitCode))" -ForegroundColor Red
            if ($f.Output) { Write-Host $f.Output }
        }
        exit 1
    }
    Write-Host ("  [TESTS] Linked {0} executables in {1:N1}s" -f $tests.Count, $swLink.Elapsed.TotalSeconds) -ForegroundColor Gray

    # Phase 3: Run compiled test executables in parallel (keep shared-CWD tests isolated at the end).
    $serialNames = @("boot_inject_regression", "check_pipeline", "crash_observer", "frame_dump_owner")
    $parallelTests = $tests | Where-Object { $serialNames -notcontains $_.BaseName }
    $serialTests   = $tests | Where-Object { $serialNames -contains $_.BaseName }

    $runWorkers = [Math]::Max(2, [Math]::Min([Math]::Floor([Environment]::ProcessorCount / 4), 8))
    Write-Host ("  [TESTS] Running {0} executables ({1} workers + {2} serial)..." -f $tests.Count, $runWorkers, $serialTests.Count) -ForegroundColor Gray
    $swRun = [Diagnostics.Stopwatch]::StartNew()
    $runFailed = @()

    $runPool = [RunspaceFactory]::CreateRunspacePool(1, $runWorkers)
    $runPool.Open()
    $runJobs = @()
    $runScript = {
        param($RepoRoot, $Name)
        $psi = New-Object Diagnostics.ProcessStartInfo
        $psi.FileName = Join-Path $RepoRoot "build\tests\$Name.exe"
        $psi.WorkingDirectory = $RepoRoot
        $psi.UseShellExecute = $false
        $psi.RedirectStandardOutput = $true
        $psi.RedirectStandardError = $true
        $psi.CreateNoWindow = $true
        $p = [Diagnostics.Process]::Start($psi)
        $errTask = $p.StandardError.ReadToEndAsync()
        $out = $p.StandardOutput.ReadToEnd()
        $err = $errTask.GetAwaiter().GetResult()
        $p.WaitForExit()
        [PSCustomObject]@{ Name = $Name; ExitCode = $p.ExitCode; Output = ($out + $err).Trim() }
    }
    try {
        foreach ($t in $parallelTests) {
            $name = $t.BaseName
            $ps = [PowerShell]::Create()
            $ps.RunspacePool = $runPool
            $null = $ps.AddScript($runScript).AddArgument($RepoRoot).AddArgument($name)
            $runJobs += [PSCustomObject]@{ Name = $name; PS = $ps; Handle = $ps.BeginInvoke() }
        }
        foreach ($j in $runJobs) {
            $res = $j.PS.EndInvoke($j.Handle)[0]
            $j.PS.Dispose()
            if ($res.ExitCode -ne 0) {
                $runFailed += $res
            }
        }
    } finally {
        $runPool.Close()
        $runPool.Dispose()
    }

    foreach ($t in $serialTests) {
        $name = $t.BaseName
        $res = & $runScript $RepoRoot $name
        if ($res.ExitCode -ne 0) {
            $runFailed += $res
        }
    }
    $swRun.Stop()
    $sw.Stop()

    if ($runFailed.Count -gt 0) {
        foreach ($f in $runFailed) {
            Write-Host "  [FAIL] Test failed: $($f.Name) (exit=$($f.ExitCode))" -ForegroundColor Red
            if ($f.Output) { Write-Host $f.Output }
        }
        exit 1
    }
    Write-Host ("  [PASS] All {0} test suites PASSED in {1:N1}s (compile {2:N1}s, link {3:N1}s, run {4:N1}s)" -f `
        $tests.Count, $sw.Elapsed.TotalSeconds, $swCompile.Elapsed.TotalSeconds, $swLink.Elapsed.TotalSeconds, $swRun.Elapsed.TotalSeconds) -ForegroundColor Green

    # Phase 4: Run Python tool unit test suites (tools/ and tools/visual_audit/).
    $pyCmd = Get-Command python -ErrorAction SilentlyContinue
    if (-not $pyCmd) { $pyCmd = Get-Command py -ErrorAction SilentlyContinue }
    if (-not $pyCmd) {
        Write-Host "  [FAIL] Python interpreter not found for tools/ unit tests." -ForegroundColor Red
        exit 1
    }
    $swPy = [Diagnostics.Stopwatch]::StartNew()
    Push-Location $RepoRoot
    try {
        foreach ($pyDir in @("tools", "tools/visual_audit")) {
            Write-Host "  [PYTHON] unittest discover -s $pyDir ..." -ForegroundColor Gray
            $pyArgs = if ($pyCmd.Name -eq "py.exe") { @("-3", "-m", "unittest", "discover", "-s", $pyDir, "-p", "test_*.py") }
                      else { @("-m", "unittest", "discover", "-s", $pyDir, "-p", "test_*.py") }
            & $pyCmd.Source @pyArgs
            if ($LASTEXITCODE -ne 0) {
                Write-Host "  [FAIL] Python unit tests in $pyDir failed (exit=$LASTEXITCODE)" -ForegroundColor Red
                exit $LASTEXITCODE
            }
        }
    } finally {
        Pop-Location
    }
    $swPy.Stop()
    Write-Host ("  [PASS] Python tool unit tests (tools/ + tools/visual_audit/) PASSED in {0:N1}s" -f $swPy.Elapsed.TotalSeconds) -ForegroundColor Green
}

function Parse-BenchMetrics([string]$Text) {
    $m = [ordered]@{}
    if ($Text -match '\(A\) Naive Immediate 2500 draws\+Map\s*:\s*CPU avg=([0-9.]+).*?GPU=([0-9.]+).*?max ([0-9.]+) FPS') {
        $m.immediate_cpu_ms = [double]$Matches[1]
        $m.immediate_gpu_ms = [double]$Matches[2]
        $m.immediate_fps    = [double]$Matches[3]
    }
    if ($Text -match '\(B\) ReplayCL ExecuteCommandList\(2500\):\s*CPU avg=([0-9.]+).*?GPU=([0-9.]+).*?max ([0-9.]+) FPS') {
        $m.replay_cl_cpu_ms = [double]$Matches[1]
        $m.replay_cl_gpu_ms = [double]$Matches[2]
        $m.replay_cl_fps    = [double]$Matches[3]
    }
    if ($Text -match '\(C\) Retained Mega-Draw \(16 buckets\)\s*:\s*CPU avg=([0-9.]+).*?GPU=([0-9.]+).*?max ([0-9.]+) FPS') {
        $m.mega_draw_cpu_ms = [double]$Matches[1]
        $m.mega_draw_gpu_ms = [double]$Matches[2]
        $m.mega_draw_fps    = [double]$Matches[3]
    }
    if ($Text -match 'MSAA 1x .*?GPU = ([0-9.]+) ms/f \(([0-9.]+) FPS') {
        $m.msaa1x_gpu_ms = [double]$Matches[1]; $m.msaa1x_fps = [double]$Matches[2]
    }
    if ($Text -match 'MSAA 4x .*?GPU = ([0-9.]+) ms/f \(([0-9.]+) FPS') {
        $m.msaa4x_gpu_ms = [double]$Matches[1]; $m.msaa4x_fps = [double]$Matches[2]
    }
    if ($Text -match 'MSAA 8x .*?GPU = ([0-9.]+) ms/f \(([0-9.]+) FPS') {
        $m.msaa8x_gpu_ms = [double]$Matches[1]; $m.msaa8x_fps = [double]$Matches[2]
    }
    if ($Text -match 'Arizona 640x540\s+\[6-StagingRing\]\s*\|\s*CPU avg=([0-9.]+).*?GPU=([0-9.]+)') {
        $m.cef_arz_cpu_ms = [double]$Matches[1]; $m.cef_arz_gpu_ms = [double]$Matches[2]
    }
    if ($Text -match 'Amazing 1920x1080 \[6-StagingRing\]\s*\|\s*CPU avg=([0-9.]+).*?GPU=([0-9.]+)') {
        $m.cef_amz_cpu_ms = [double]$Matches[1]; $m.cef_amz_gpu_ms = [double]$Matches[2]
    }
    if ($Text -match '2\.05M Ray-Tri LOS: Scalar=([0-9.]+) ms .*?SSE2-4wide=([0-9.]+) ms') {
        $m.los_scalar_ms = [double]$Matches[1]; $m.los_sse2_ms = [double]$Matches[2]
    }
    return $m
}

function Gate-Bench([bool]$SaveBaseline) {
    Step-Banner "[GATE 4] HARDWARE GPU/CPU FPS BENCHMARK (tools\mc_bench.cpp)"
    if (-not $SaveBaseline) {
        if (-not (Test-Path -LiteralPath $BaselinePath -PathType Leaf)) {
            throw "No benchmark baseline at build\bench_baseline.json. Run 'check.bat save-baseline' on a known-good build first."
        }
        try {
            $base = Get-Content -LiteralPath $BaselinePath -Raw | ConvertFrom-Json
        } catch {
            throw "Benchmark baseline build\bench_baseline.json is unreadable ($($_.Exception.Message)). Re-run 'check.bat save-baseline' on a known-good build."
        }
    }
    $outFile = Join-Path $RepoRoot "build\tests\mc_bench_last.txt"
    $bat = @"
if not exist build\tests mkdir build\tests
powershell -NoProfile -ExecutionPolicy Bypass -File tools\gen_nv13_shaders.ps1 -OutDir build || exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /arch:SSE2 /W4 /WX /utf-8 /DNOMINMAX /Ibuild tools\mc_bench.cpp /Fo:build\tests\ /Fe:build\tests\mc_bench.exe d3d11.lib dxgi.lib d3dcompiler.lib winmm.lib || exit /b 1
build\tests\mc_bench.exe > "$outFile"
exit /b %ERRORLEVEL%
"@
    if (Test-Path -LiteralPath $outFile) { Remove-Item -LiteralPath $outFile -Force }
    $rc = Run-InVs32 $bat
    if (Test-Path $outFile) {
        $txt = Get-Content -Path $outFile -Raw
        Write-Host $txt
    } else {
        $txt = ""
    }
    if ($rc -ne 0) {
        Write-Host "  [FAIL] mc_bench.exe failed (exit=$rc)" -ForegroundColor Red
        exit $rc
    }

    $cur = Parse-BenchMetrics $txt
    $fpsKeys = @("immediate_fps", "replay_cl_fps", "mega_draw_fps", "msaa1x_fps", "msaa4x_fps", "msaa8x_fps")
    $msKeys = @("cef_arz_gpu_ms", "cef_amz_gpu_ms", "los_sse2_ms")
    foreach ($k in ($fpsKeys + $msKeys)) {
        if (-not $cur.Contains($k) -or [double]$cur[$k] -le 0) {
            throw "Missing or invalid benchmark metric '$k'. Baseline left unchanged."
        }
    }
    if ($SaveBaseline) {
        $cur | ConvertTo-Json -Depth 4 | Set-Content -Path $BaselinePath -Encoding UTF8
        Write-Host "  [BASELINE] Saved local FPS baseline -> build\bench_baseline.json" -ForegroundColor Yellow
        return
    }
    foreach ($k in ($fpsKeys + $msKeys)) {
        $value = [double]$base.$k
        if ($value -le 0 -or [double]::IsNaN($value) -or [double]::IsInfinity($value)) {
            throw "Missing or invalid baseline metric '$k'. Review the local baseline."
        }
    }
    Write-Host ""
    Write-Host "  --- BASELINE DIFF (vs build\bench_baseline.json) ---" -ForegroundColor Cyan
    $regressions = 0
    foreach ($k in ($fpsKeys + $msKeys)) {
        # Compare decimal measurements directly so exact boundaries cannot round into failures.
        $c = [decimal]$cur[$k]
        $b = [decimal]$base.$k
        $pct = (($c - $b) / $b) * 100
        if ($k -in $fpsKeys) {
            $regressed = $c * 100 -lt $b * 85
            $faster = $pct -gt 5
            $fmt = "  {0} {1,-16}: {2,7:N0} FPS  (base {3,7:N0}, {4:+0.0;-0.0;0.0}%)"
        } else {
            $regressed = $c * 100 -gt $b * 125
            $faster = $pct -lt -5
            $fmt = "  {0} {1,-16}: {2,7:N3} ms   (base {3,7:N3}, {4:+0.0;-0.0;0.0}%)"
        }
        $tag = if ($regressed) { $regressions++; "[REGR]" } elseif ($faster) { "[FAST]" } else { "[ OK ]" }
        $clr = if ($regressed) { "Red" } elseif ($faster) { "Green" } else { "Gray" }
        Write-Host ($fmt -f $tag, $k, $c, $b, $pct) -ForegroundColor $clr
    }
    if ($regressions -gt 0) {
        throw "Detected $regressions performance regression(s) vs baseline."
    } else {
        Write-Host "  [PASS] Zero performance regressions vs baseline." -ForegroundColor Green
    }
}

function Gate-Analyze {
    Step-Banner "[STATIC ANALYSIS] MSVC /analyze AUDIT ACROSS src/"

    $sources = Join-Path $RepoRoot "build\analysis_sources.rsp"
    $null = New-Item -ItemType Directory -Path (Split-Path $sources) -Force
    & (Join-Path $PSScriptRoot "write_msvc_sources.ps1") -RepoRoot $RepoRoot -OutputPath $sources

    $bat = @"
if not exist build\analyze_obj mkdir build\analyze_obj
powershell -NoProfile -ExecutionPolicy Bypass -File tools\gen_nv13_shaders.ps1 -OutDir build || exit /b 1
if not exist build\precompiled_shaders.h (
    cl /nologo /O2 /MT /EHsc /std:c++20 /utf-8 tools\gen_shaders.cpp /Fo:build\ /Fe:build\gen_shaders.exe d3dcompiler.lib >nul || exit /b 1
    build\gen_shaders.exe build\precompiled_shaders.h || exit /b 1
)
cl /nologo /MP /c /O2 /arch:SSE2 /MT /GR- /EHs-c- /W4 /analyze:only /analyze:external- /external:anglebrackets /external:W0 /std:c++20 /utf-8 /DNDEBUG /DNOMINMAX /DMC_HAS_PRECOMPILED_SHADERS /Isrc /Ibuild /Fo"build\analyze_obj\\" @"build\analysis_sources.rsp" > "build\static_analysis.log" 2>&1
exit /b %ERRORLEVEL%
"@
    if (Test-Path -LiteralPath $AnalyzeLog) { Remove-Item -LiteralPath $AnalyzeLog -Force }
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $rc = Run-InVs32 $bat
    $sw.Stop()
    if ($rc -ne 0) { throw "MSVC /analyze failed (exit=$rc). See $AnalyzeLog" }
    if (-not (Test-Path -LiteralPath $AnalyzeLog) -or (Get-Item -LiteralPath $AnalyzeLog).Length -eq 0) {
        throw "MSVC /analyze produced no report."
    }
    $lines = Get-Content -LiteralPath $AnalyzeLog
    $warns = $lines | Where-Object { $_ -match 'warning C\d+:' }
    Write-Host ("  Completed /analyze in {0:N1}s (exit={1}) | Total analyzer warnings: {2}" -f $sw.Elapsed.TotalSeconds, $rc, $warns.Count) -ForegroundColor Cyan
    if ($warns.Count -gt 0) {
        Write-Host "  Top warning codes:" -ForegroundColor Yellow
        $warns | ForEach-Object { if ($_ -match 'warning (C\d+):') { $Matches[1] } } |
            Group-Object | Sort-Object Count -Descending | Select-Object -First 12 |
            ForEach-Object { Write-Host ("    {0}: {1} occurrences" -f $_.Name, $_.Count) }
        Write-Host "  Full log saved to: build\static_analysis.log" -ForegroundColor Gray
    }
}

if ($MyInvocation.InvocationName -eq ".") { return }

switch ($Mode.ToLowerInvariant()) {
    "fast" {
        Gate-Loc; Gate-Build; Gate-Tests
    }
    "tests" {
        Gate-Tests
    }
    "bench" {
        Gate-Bench $false
    }
    "save-baseline" {
        Gate-Loc; Gate-Build; Gate-Tests; Gate-Bench $true
    }
    "analyze" {
        Gate-Analyze
    }
    default {
        Gate-Loc; Gate-Build; Gate-Tests; Gate-Bench $false
    }
}

Write-Host ""
Write-Host "PIPELINE COMPLETE ($Mode)." -ForegroundColor Green
