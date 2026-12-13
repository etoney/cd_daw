# Crucible's Overlord on Windows: its Python and libraries, and its place in the Claude app's settings.
#   overlord.ps1 -Setup        install or update its Python and libraries (the installer runs this; needs the internet)
#   overlord.ps1 -Check        say whether everything is in place
#   overlord.ps1 -Connect      add it to Claude (claude_desktop_config.json) as "crucible", keeping everything else
#   overlord.ps1 -Disconnect   take it out again (the uninstaller runs this)
# Everything per user lives in %LOCALAPPDATA%\Castle Danger\Crucible Overlord; Claude starts it with uv directly.
param([switch]$Setup, [switch]$Check, [switch]$Connect, [switch]$Disconnect)
$ErrorActionPreference = 'Stop'
$Here = Split-Path -Parent $PSScriptRoot                  # ...\CDMC Crucible\Overlord
$Data = Join-Path $env:LOCALAPPDATA 'Castle Danger\Crucible Overlord'
$UV = Join-Path $Here 'bin\uv.exe'
$UvEnv = [ordered]@{
  UV_PROJECT_ENVIRONMENT = (Join-Path $Data 'venv'); UV_PYTHON_INSTALL_DIR = (Join-Path $Data 'python')
  UV_CACHE_DIR = (Join-Path $Data 'cache'); UV_PYTHON_BIN_DIR = (Join-Path $Data 'python-bin')
  UV_PYTHON_PREFERENCE = 'only-managed'; UV_NO_PROGRESS = '1'
}
foreach ($k in $UvEnv.Keys) { Set-Item "env:$k" $UvEnv[$k] }
New-Item -ItemType Directory -Force $Data | Out-Null
$Sync = @('--project', $Here, '--frozen', '--no-dev', '--no-editable', '--python', '3.12')
$Cfg = Join-Path $env:APPDATA 'Claude\claude_desktop_config.json'

function Read-Config {
  if ((Test-Path $Cfg) -and (Get-Content $Cfg -Raw).Trim()) { return (Get-Content $Cfg -Raw | ConvertFrom-Json) }
  return New-Object PSObject
}
function Write-Config($c) {
  New-Item -ItemType Directory -Force (Split-Path $Cfg) | Out-Null
  [IO.File]::WriteAllText($Cfg, ($c | ConvertTo-Json -Depth 30) + "`n", (New-Object Text.UTF8Encoding $false))
}

if ($Setup) {
  & $UV python install 3.12; if ($LASTEXITCODE) { exit $LASTEXITCODE }
  & $UV sync @Sync; exit $LASTEXITCODE
}
if ($Check) {
  & $UV run @Sync python -c "import crucible_overlord.server, numpy, scipy, soundfile, mcp; print('Crucible Overlord is ready')"
  exit $LASTEXITCODE
}
if ($Connect) {
  try { $c = Read-Config } catch { Write-Host 'SKIPPED: claude_desktop_config.json is not valid JSON, so it was left alone'; exit 0 }
  if ((Test-Path $Cfg) -and -not (Test-Path "$Cfg.before-crucible")) { Copy-Item $Cfg "$Cfg.before-crucible" }
  if (-not $c.PSObject.Properties['mcpServers']) { $c | Add-Member -NotePropertyName mcpServers -NotePropertyValue (New-Object PSObject) }
  $entry = [ordered]@{ command = $UV; args = @('run') + $Sync + @('crucible-overlord'); env = $UvEnv }
  if ($c.mcpServers.PSObject.Properties['crucible']) { $c.mcpServers.crucible = $entry }
  else { $c.mcpServers | Add-Member -NotePropertyName crucible -NotePropertyValue $entry }
  Write-Config $c
  Write-Host 'Crucible is connected to Claude (quit and reopen Claude)'
  exit 0
}
if ($Disconnect) {
  if (-not (Test-Path $Cfg)) { exit 0 }
  try { $c = Read-Config } catch { exit 0 }
  if ($c.PSObject.Properties['mcpServers'] -and $c.mcpServers.PSObject.Properties['crucible']) {
    $c.mcpServers.PSObject.Properties.Remove('crucible'); Write-Config $c
  }
  exit 0
}
Write-Host 'overlord.ps1 -Setup | -Check | -Connect | -Disconnect'
