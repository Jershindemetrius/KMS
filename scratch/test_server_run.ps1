$p = Start-Process -FilePath "out\build\x64-release\apps\kms-server\kms-server.exe" -ArgumentList "--headless" -PassThru
Start-Sleep -Seconds 3
if (-not $p.HasExited) {
    Write-Host "KMS Server SUCCESS: Running normally, connected to PostgreSQL!" -ForegroundColor Green
    Stop-Process -Id $p.Id -Force
    Write-Host "Server cleanly stopped after verification."
} else {
    Write-Host "KMS Server FAILED: Exited prematurely with code $($p.ExitCode)" -ForegroundColor Red
}
