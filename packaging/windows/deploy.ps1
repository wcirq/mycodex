param(
    [Parameter(Mandatory = $true)][string]$QtBin,
    [string]$BuildDir = ".work/build/windows",
    [string]$OutputDir = ".work/packages/windows-bundle",
    [string]$VcInstallDir = "",
    [string]$ToolPayloadDir = "",
    [switch]$UpdateExisting
)

$ErrorActionPreference = "Stop"
$projectRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot "../..")).Path
$buildPath = (Resolve-Path -LiteralPath (Join-Path $projectRoot $BuildDir)).Path
$qtBinPath = (Resolve-Path -LiteralPath $QtBin).Path
$deployTool = Join-Path $qtBinPath "windeployqt.exe"
$backendSource = Join-Path $buildPath "Release/workbenchd.exe"
$cliSource = Join-Path $buildPath "Release/workbench.exe"
$desktopSource = Join-Path $buildPath "Release/workbench-desktop.exe"
$progressSource = Join-Path $buildPath "Release/workbench-progress.exe"
$packagePath = [System.IO.Path]::GetFullPath((Join-Path $projectRoot $OutputDir))
if (-not $VcInstallDir) { $VcInstallDir = $env:VCINSTALLDIR }
if (-not $VcInstallDir) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio/Installer/vswhere.exe"
    if (Test-Path -LiteralPath $vswhere) {
        $vsPath = & $vswhere -latest -products "*" -property installationPath
        if ($vsPath) { $VcInstallDir = Join-Path $vsPath "VC" }
    }
}
if (-not $VcInstallDir -or -not (Test-Path -LiteralPath $VcInstallDir -PathType Container)) {
    throw "Visual C++ redistributable source not found. Pass -VcInstallDir to include its installer."
}

foreach ($required in @($deployTool, $backendSource, $cliSource, $desktopSource, $progressSource)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Missing required file: $required"
    }
}
if (Test-Path -LiteralPath $packagePath) {
    if (-not $UpdateExisting -and (Get-ChildItem -LiteralPath $packagePath -Force | Select-Object -First 1)) {
        throw "Output directory is not empty: $packagePath. Use -UpdateExisting or choose a new -OutputDir."
    }
} else {
    New-Item -ItemType Directory -Path $packagePath -Force | Out-Null
}

Copy-Item -LiteralPath $backendSource -Destination $packagePath -Force
Copy-Item -LiteralPath $cliSource -Destination $packagePath -Force
Copy-Item -LiteralPath $desktopSource -Destination $packagePath -Force
Copy-Item -LiteralPath $progressSource -Destination $packagePath -Force
if ($ToolPayloadDir) {
    $toolPath = (Resolve-Path -LiteralPath $ToolPayloadDir).Path
    foreach ($toolName in @("git", "python")) {
        $source = Join-Path $toolPath "versions/$toolName"
        if (Test-Path -LiteralPath $source -PathType Container) {
            $destination = Join-Path $packagePath "tools/versions/$toolName"
            New-Item -ItemType Directory -Path $destination -Force | Out-Null
            Get-ChildItem -LiteralPath $source -Force | ForEach-Object {
                Copy-Item -LiteralPath $_.FullName -Destination $destination -Recurse -Force
            }
        }
    }
}

$savedPath = $env:Path
$savedVcInstallDir = $env:VCINSTALLDIR
try {
    $env:Path = "$qtBinPath;$savedPath"
    $env:VCINSTALLDIR = $VcInstallDir
    & $deployTool --release --no-translations --compiler-runtime --force --include-plugins qwindows --dir $packagePath (Join-Path $packagePath "workbench-desktop.exe")
    if ($LASTEXITCODE -ne 0) { throw "windeployqt failed for desktop: $LASTEXITCODE" }
    & $deployTool --release --no-translations --compiler-runtime --force --include-plugins qwindows --dir $packagePath (Join-Path $packagePath "workbench-progress.exe")
    if ($LASTEXITCODE -ne 0) { throw "windeployqt failed for progress viewer: $LASTEXITCODE" }
    & $deployTool --release --no-translations --compiler-runtime --force --include-plugins qsqlite --dir $packagePath (Join-Path $packagePath "workbenchd.exe")
    if ($LASTEXITCODE -ne 0) { throw "windeployqt failed for backend: $LASTEXITCODE" }
    & $deployTool --release --no-translations --compiler-runtime --force --dir $packagePath (Join-Path $packagePath "workbench.exe")
    if ($LASTEXITCODE -ne 0) { throw "windeployqt failed for TUI: $LASTEXITCODE" }
} finally {
    $env:Path = $savedPath
    $env:VCINSTALLDIR = $savedVcInstallDir
}

foreach ($required in @("Qt6Core.dll", "Qt6Network.dll", "Qt6Sql.dll", "Qt6Widgets.dll", "platforms/qwindows.dll", "sqldrivers/qsqlite.dll", "vc_redist.x64.exe")) {
    if (-not (Test-Path -LiteralPath (Join-Path $packagePath $required) -PathType Leaf)) {
        throw "Deployment is missing $required"
    }
}

Copy-Item -LiteralPath (Join-Path $projectRoot "docs/licensing-and-deployment.md") -Destination (Join-Path $packagePath "QT-LICENSE-NOTES.md") -Force
Copy-Item -LiteralPath (Join-Path $projectRoot "docs/prompts-and-api.md") -Destination (Join-Path $packagePath "API-AND-PROMPTS.md") -Force
Copy-Item -LiteralPath (Join-Path $projectRoot "docs/workflow-design.md") -Destination (Join-Path $packagePath "WORKFLOW-DESIGN.md") -Force
Copy-Item -LiteralPath (Join-Path $projectRoot "docs/workflow-visualization.md") -Destination (Join-Path $packagePath "WORKFLOW-VISUALIZATION.md") -Force
Copy-Item -LiteralPath (Join-Path $projectRoot "docs/ipc-events.md") -Destination (Join-Path $packagePath "IPC-EVENTS.md") -Force
Copy-Item -LiteralPath (Join-Path $projectRoot "docs/capabilities-and-execution-flow.md") -Destination (Join-Path $packagePath "CAPABILITIES-AND-FLOW.md") -Force
Copy-Item -LiteralPath (Join-Path $projectRoot "docs/runtime-layout.md") -Destination (Join-Path $packagePath "RUNTIME-TOOLS.md") -Force
Copy-Item -LiteralPath (Join-Path $projectRoot "docs/background-jobs.md") -Destination (Join-Path $packagePath "BACKGROUND-JOBS.md") -Force
Copy-Item -LiteralPath (Join-Path $projectRoot "docs/zhizengzeng-and-attachments.md") -Destination (Join-Path $packagePath "MODELS-AND-ATTACHMENTS.md") -Force
@'
@echo off
cd /d "%~dp0"
workbench.exe tui
cmd /k
'@ | Set-Content -LiteralPath (Join-Path $packagePath "Open-TUI.cmd") -Encoding Ascii
@'
@echo off
cd /d "%~dp0"
workbench.exe --help
cmd /k
'@ | Set-Content -LiteralPath (Join-Path $packagePath "Open-CLI.cmd") -Encoding Ascii
Write-Output "Ready: $packagePath"
Write-Output "Open workbench-desktop.exe for the GUI; Open-TUI.cmd for the full-screen TUI; Open-CLI.cmd for commands."
Write-Output "workbench-progress.exe is launched from chat to inspect a background job; closing that window does not cancel the job."
