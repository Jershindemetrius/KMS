$jsonContent = @'
{
  "server": {
    "name": "Karunya Monitoring System Server",
    "environment": "Campus-Production",
    "version": "1.0.0"
  },
  "network": {
    "bindAddress": "0.0.0.0",
    "httpPort": 8080,
    "httpsPort": 8443,
    "wssPort": 8444,
    "enableTls": false
  },
  "database": {
    "storageBackend": "postgres",
    "host": "127.0.0.1",
    "port": 5432,
    "dbName": "kms_db",
    "user": "postgres",
    "password": "Zanvis@2026",
    "sslMode": "prefer"
  },
  "monitoring": {
    "maxGridFps": 10,
    "maxFocusFps": 30,
    "heartbeatTimeoutSeconds": 15,
    "maxConcurrentDevices": 120
  }
}
'@

$paths = @(
    "$env:APPDATA\Karunya\KMS\config\server_config.json",
    "$env:LOCALAPPDATA\Karunya\KMS\config\server_config.json",
    "$env:ProgramData\Karunya\KMS\config\server_config.json"
)

foreach ($p in $paths) {
    $dir = Split-Path -Path $p -Parent
    if (-not (Test-Path $dir)) {
        New-Item -ItemType Directory -Path $dir -Force | Out-Null
    }
    Set-Content -Path $p -Value $jsonContent -Encoding UTF8
    Write-Host "Wrote config to: $p"
}
