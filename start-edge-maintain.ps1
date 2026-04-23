$projectLinuxPath = "/mnt/c/Users/29468/Desktop/interface transition/codex-backup/edge_maintain_prj1"

$ipOutput = wsl hostname -I 2>$null | Out-String
if (-not $ipOutput) {
    Write-Error "Failed to get WSL IP."
    exit 1
}

$ipParts = $ipOutput.Trim().Split(' ', [System.StringSplitOptions]::RemoveEmptyEntries)
if (-not $ipParts -or $ipParts.Count -eq 0) {
    Write-Error "Failed to parse WSL IP."
    exit 1
}

$ip = $ipParts[0]
$cmdArg = "wsl bash -lc ""cd '$projectLinuxPath' && ./edge-maintain-goahead"""
Start-Process -WindowStyle Hidden -FilePath "cmd.exe" -ArgumentList "/k", $cmdArg

$url = "http://$ip`:8081/index.html"
$deadline = (Get-Date).AddSeconds(20)
$ready = $false

while ((Get-Date) -lt $deadline) {
    try {
        $response = Invoke-WebRequest -UseBasicParsing -Uri $url -TimeoutSec 2
        if ($response.StatusCode -eq 200) {
            $ready = $true
            break
        }
    } catch {
    }
    Start-Sleep -Milliseconds 500
}

if (-not $ready) {
    Write-Error "Service did not become ready: $url"
    exit 1
}

Write-Host "Service ready: $url"
Start-Process $url
