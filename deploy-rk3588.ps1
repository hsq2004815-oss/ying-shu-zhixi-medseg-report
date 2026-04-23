param(
  [Parameter(Mandatory = $true)]
  [string]$BoardHost,

  [string]$BoardUser = "root",

  [string]$RemoteBase = "/home/root/codex-backup",

  [switch]$SkipBuild,

  [switch]$SkipStart
)

$ErrorActionPreference = "Stop"

$projectRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$localParent = Split-Path -Parent $projectRoot
$archivePath = Join-Path $env:TEMP "edge_maintain_rk3588_bundle.tar.gz"
$remoteArchive = "/tmp/edge_maintain_rk3588_bundle.tar.gz"
$remoteProject = "$RemoteBase/edge_maintain_prj1"
$sshTarget = "$BoardUser@$BoardHost"

function Require-Command([string]$Name) {
  if (-not (Get-Command $Name -ErrorAction SilentlyContinue)) {
    throw "Missing required command: $Name"
  }
}

Require-Command "ssh"
Require-Command "scp"
Require-Command "tar"

Write-Host "[1/5] Creating deploy bundle..."
if (Test-Path $archivePath) {
  Remove-Item $archivePath -Force
}
tar -czf $archivePath -C $localParent edge_maintain_prj1 libgoahead

Write-Host "[2/5] Preparing remote directory..."
ssh $sshTarget "mkdir -p '$RemoteBase'"

Write-Host "[3/5] Uploading bundle to $sshTarget..."
scp $archivePath "${sshTarget}:${remoteArchive}"

Write-Host "[4/5] Extracting bundle on board..."
ssh $sshTarget "tar -xzf '$remoteArchive' -C '$RemoteBase'"

if (-not $SkipBuild) {
  Write-Host "[5/5] Building project on board..."
  ssh $sshTarget "bash '$remoteProject/scripts/build_board_native.sh'"
}

if (-not $SkipStart) {
  Write-Host "Starting service on board..."
  ssh $sshTarget "bash '$remoteProject/scripts/start_board.sh'"
}

Write-Host
Write-Host "Remote project path: $remoteProject"
Write-Host "Next start command:  ssh $sshTarget `"bash '$remoteProject/scripts/start_board.sh'`""
Write-Host "Next stop command:   ssh $sshTarget `"bash '$remoteProject/scripts/stop_board.sh'`""
