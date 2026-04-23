wsl bash -lc "pkill -f edge-maintain-goahead || true" 2>$null
Write-Host "edge-maintain-goahead stopped"
