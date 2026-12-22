# Crucible's Overlord on Windows: its Python and libraries, and its place in Claude's settings.
#   overlord.ps1 -Setup        install or update its Python and libraries, then make sure the server starts (the
#                              installer runs this; needs the internet). Up to 3 tries; everything goes to setup.log.
#   overlord.ps1 -Check        say whether everything is in place (installs nothing)
#   overlord.ps1 -Connect      add it as "crucible" to the Claude app (claude_desktop_config.json) and to Claude Code
#                              (~\.claude.json, user scope), keeping everything else
#   overlord.ps1 -Disconnect   take it out of both again (the uninstaller runs this)
# Everything per user lives in %LOCALAPPDATA%\Castle Danger\Crucible Overlord; Claude starts it with uv directly.
# Exit codes: 0 ready, 1 failed (setup.log says why).
param([switch]$Setup, [switch]$Check, [switch]$Connect, [switch]$Disconnect)
$ErrorActionPreference = 'Stop'
$Here = Split-Path -Parent $PSScriptRoot                  # ...\CDMC Crucible\Overlord
$Data = Join-Path $env:LOCALAPPDATA 'Castle Danger\Crucible Overlord'
$UV = Join-Path $Here 'bin\uv.exe'
# The Python Overlord runs on: a plain copy of the one uv downloads. uv reaches its own through a folder link (a
# junction, cpython-3.12-windows-...), and some Windows setups refuse to follow one ("untrusted mount point", error
# 448), so nothing here goes through it: uv is always given this python.exe by its path.
$PyDir = Join-Path $Data 'python312'
$Py = Join-Path $PyDir 'python.exe'
$Managed = Join-Path $Data 'python'                       # where uv unpacks its download
$UvEnv = [ordered]@{
  UV_PROJECT_ENVIRONMENT = (Join-Path $Data 'venv'); UV_PYTHON_INSTALL_DIR = $Managed
  UV_CACHE_DIR = (Join-Path $Data 'cache'); UV_PYTHON_BIN_DIR = (Join-Path $Data 'python-bin')
  UV_PYTHON_PREFERENCE = 'system'; UV_PYTHON_DOWNLOADS = 'never'; UV_NO_PROGRESS = '1'
}
foreach ($k in $UvEnv.Keys) { Set-Item "env:$k" $UvEnv[$k] }
New-Item -ItemType Directory -Force $Data | Out-Null
$Log = Join-Path $Data 'setup.log'
$Sync = @('--project', $Here, '--frozen', '--no-dev', '--no-editable', '--python', $Py)

function Say([string]$s) { Write-Host $s; Add-Content -Path $Log -Value $s -Encoding UTF8 }
function Join-Args([string[]]$a) { ($a | ForEach-Object { if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ } }) -join ' ' }
# Runs uv with its output (both streams) into setup.log, not to the console, so nothing is lost when the installer
# runs this hidden. Returns uv's exit code.
function Uv([string[]]$a, [int]$timeoutS = 0, [string]$stdin = '') {
  $o = [IO.Path]::GetTempFileName(); $e = [IO.Path]::GetTempFileName()
  $sp = @{ FilePath = $UV; ArgumentList = (Join-Args $a); NoNewWindow = $true; PassThru = $true; RedirectStandardOutput = $o; RedirectStandardError = $e }
  if ($stdin) { $sp.RedirectStandardInput = $stdin }
  Add-Content -Path $Log -Value ("> uv " + (Join-Args $a)) -Encoding UTF8
  $p = Start-Process @sp
  $null = $p.Handle   # Windows PowerShell only keeps the exit code of a process whose handle was taken at the start
  $code = 0
  if ($timeoutS -gt 0) {
    if (-not $p.WaitForExit($timeoutS * 1000)) { try { $p.Kill() } catch {}; $code = -1 }   # still running: it started
    else { $code = $p.ExitCode }
  } else { $p.WaitForExit(); $code = $p.ExitCode }
  if ($null -eq $code) { $code = 1 }   # no exit code at all: count it as failed, and say so below
  foreach ($f in $o, $e) { Get-Content $f -ErrorAction SilentlyContinue | Add-Content -Path $Log -Encoding UTF8; Remove-Item $f -ErrorAction SilentlyContinue }
  Add-Content -Path $Log -Value ("  exit " + $code) -Encoding UTF8
  return $code
}
function Python-Runs {
  if (-not (Test-Path $Py)) { return $false }
  try { $v = & $Py -I -c 'import sys, ssl, ctypes; print(sys.version_info[1])' 2>$null; return ("$v".Trim() -eq '12') } catch { return $false }
}
# Puts Python in $PyDir. uv downloads and unpacks it first and makes its folder link last, so when only the link
# fails ("Failed to create Python minor version link directory") the real Python folder is there all the same.
function Get-Python {
  if (Python-Runs) { return $true }
  $env:UV_PYTHON_DOWNLOADS = 'manual'
  $null = Uv @('python', 'install', '3.12')
  $env:UV_PYTHON_DOWNLOADS = 'never'
  $real = Get-ChildItem $Managed -Directory -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -match '^cpython-3\.12\.(\d+)-windows' -and -not ($_.Attributes -band [IO.FileAttributes]::ReparsePoint) } |
    Sort-Object { [int]([regex]::Match($_.Name, '^cpython-3\.12\.(\d+)').Groups[1].Value) } | Select-Object -Last 1
  if (-not $real) { Say "Python 3.12 wasn't downloaded (see above)"; return $false }
  $r = & "$env:SystemRoot\System32\robocopy.exe" $real.FullName $PyDir /E /XJ /R:2 /W:2 /NFL /NDL /NJH /NJS /NP
  if ($LASTEXITCODE -ge 8) { Say "Python couldn't be copied to $PyDir (robocopy $LASTEXITCODE): $r"; return $false }
  if (-not (Python-Runs)) { Say "The Python in $PyDir doesn't start"; return $false }
  Say "Python: $Py (from $($real.Name))"
  return $true
}
# Ready = the libraries import without installing anything, and the server itself starts. With its input closed the
# MCP server either ends cleanly (0) or keeps waiting for Claude (still running after 20 s): both mean it started.
function Ready {
  if ((Uv (@('run', '--no-sync') + $Sync + @('python', '-c', 'import crucible_overlord.server, numpy, scipy, soundfile, mcp'))) -ne 0) { return $false }
  $empty = [IO.Path]::GetTempFileName()
  $c = Uv (@('run', '--no-sync') + $Sync + @('crucible-overlord')) 20 $empty
  Remove-Item $empty -ErrorAction SilentlyContinue
  return ($c -eq 0 -or $c -eq -1)
}

# Claude's settings file. Claude for Windows from claude.ai installs as a packaged (MSIX) app: once it has saved its
# own settings it reads them from its package folder (...\Packages\Claude_<id>\LocalCache\Roaming\Claude), not from
# %APPDATA%\Claude. So both are written: the plain one (older installs, and where the packaged app looks first-time)
# and every packaged Claude's own copy that exists.
function Config-Files {
  $list = @(Join-Path $env:APPDATA 'Claude\claude_desktop_config.json')
  $pk = Join-Path $env:LOCALAPPDATA 'Packages'
  if (Test-Path $pk) {
    foreach ($d in Get-ChildItem $pk -Directory -Filter 'Claude_*' -ErrorAction SilentlyContinue) {
      $list += Join-Path $d.FullName 'LocalCache\Roaming\Claude\claude_desktop_config.json'
    }
  }
  return $list
}
function Read-Config($Cfg) {
  if ((Test-Path $Cfg) -and (Get-Content $Cfg -Raw).Trim()) { return (Get-Content $Cfg -Raw | ConvertFrom-Json) }
  return New-Object PSObject
}
function Write-Config($Cfg, $c) {
  New-Item -ItemType Directory -Force (Split-Path $Cfg) | Out-Null
  [IO.File]::WriteAllText($Cfg, ($c | ConvertTo-Json -Depth 30) + "`n", (New-Object Text.UTF8Encoding $false))
}
# Claude Code (the desktop app's Code view, and the claude command) keeps its own list in ~\.claude.json, a big file
# it also keeps its state in. It's edited by claude_code.py with the Python Overlord already installed (Python keeps
# the file as it is, which PowerShell's JSON can't promise).
function Claude-Code([string]$mode, $entry) {
  $script = Join-Path $PSScriptRoot 'claude_code.py'   # (PowerShell's names ignore case: not $py, that's $Py)
  $args2 = @('run', '--no-project', '--python', $Py, 'python', $script, $mode)
  if ($entry) {
    $f = Join-Path $Data 'claude-code-entry.json'
    [IO.File]::WriteAllText($f, ($entry | ConvertTo-Json -Depth 10), (New-Object Text.UTF8Encoding $false))
    $args2 += $f
  }
  $c = Uv $args2 60
  if ($c -eq 0) { Write-Host "Claude Code: $mode done" } else { Write-Host "Claude Code: $mode didn't work (see $Log)" }
}

if ($Setup) {
  Remove-Item (Join-Path $Data 'setup-ok'), (Join-Path $Data 'setup-failed') -ErrorAction SilentlyContinue
  Say "== Setup $(Get-Date -Format s) as $env:USERNAME, uv $((& $UV --version) 2>$null)"
  for ($try = 1; $try -le 3; $try++) {
    $ok = (Get-Python) -and ((Uv (@('sync') + $Sync)) -eq 0) -and (Ready)
    if ($ok) {
      # uv's own copy (and its link) isn't used any more: the link first, by itself, then the rest
      Get-ChildItem $Managed -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint } |
        ForEach-Object { try { [IO.Directory]::Delete($_.FullName) } catch {} }
      Remove-Item $Managed -Recurse -Force -ErrorAction SilentlyContinue
      Say 'Crucible Overlord is ready'; Set-Content (Join-Path $Data 'setup-ok') (Get-Date -Format s); exit 0 }
    Say "try $try didn't work"
    if ($try -lt 3) { Start-Sleep -Seconds (5 * $try) }
  }
  Say "Crucible Overlord's setup failed. What went wrong is in $Log"
  Set-Content (Join-Path $Data 'setup-failed') $Log
  exit 1
}
if ($Check) {
  Say "== Check $(Get-Date -Format s)"
  if (Ready) { Say 'Crucible Overlord is ready'; exit 0 }
  Say "Crucible Overlord isn't ready: run the installer again (details in $Log)"; exit 1
}
if ($Connect) {
  $entry = [ordered]@{ command = $UV; args = @('run') + $Sync + @('crucible-overlord'); env = $UvEnv }
  foreach ($Cfg in Config-Files) {
    try { $c = Read-Config $Cfg } catch { Write-Host "SKIPPED: $Cfg is not valid JSON, so it was left alone"; continue }
    if ((Test-Path $Cfg) -and -not (Test-Path "$Cfg.before-crucible")) { Copy-Item $Cfg "$Cfg.before-crucible" }
    if (-not $c.PSObject.Properties['mcpServers']) { $c | Add-Member -NotePropertyName mcpServers -NotePropertyValue (New-Object PSObject) }
    if ($c.mcpServers.PSObject.Properties['crucible']) { $c.mcpServers.crucible = $entry }
    else { $c.mcpServers | Add-Member -NotePropertyName crucible -NotePropertyValue $entry }
    Write-Config $Cfg $c
    Write-Host "Crucible is in $Cfg"
  }
  $cc = [ordered]@{ type = 'stdio'; command = $UV; args = @('run') + $Sync + @('crucible-overlord'); env = $UvEnv }
  Claude-Code 'add' $cc
  Write-Host 'Crucible is connected to Claude (quit Claude fully, from the tray too, and reopen it)'
  exit 0
}
if ($Disconnect) {
  foreach ($Cfg in Config-Files) {
    if (-not (Test-Path $Cfg)) { continue }
    try { $c = Read-Config $Cfg } catch { continue }
    if ($c.PSObject.Properties['mcpServers'] -and $c.mcpServers.PSObject.Properties['crucible']) {
      $c.mcpServers.PSObject.Properties.Remove('crucible'); Write-Config $Cfg $c
    }
  }
  try { Claude-Code 'remove' $null } catch {}
  exit 0
}
Write-Host 'overlord.ps1 -Setup | -Check | -Connect | -Disconnect'
