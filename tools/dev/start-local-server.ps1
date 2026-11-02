# Development launcher only; use packaging/product/deploy.py for new deployments.
$ErrorActionPreference = 'Stop'

$repositoryRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Set-Location -LiteralPath $repositoryRoot

$serverConfigPath = Join-Path $repositoryRoot 'config\local\server.identity.json'
$httpAddress = '127.0.0.1'
$httpPort = 8000
if (Test-Path -LiteralPath $serverConfigPath -PathType Leaf) {
    $serverConfig = Get-Content -LiteralPath $serverConfigPath -Raw | ConvertFrom-Json
    if ($serverConfig.http.listenAddress) { $httpAddress = $serverConfig.http.listenAddress }
    if ($serverConfig.http.port) { $httpPort = $serverConfig.http.port }
}
$baseUrl = "http://${httpAddress}:${httpPort}"

try {
    $healthResponse = Invoke-WebRequest -UseBasicParsing -Uri "$baseUrl/api/v1/health" -TimeoutSec 2
    $health = $healthResponse.Content | ConvertFrom-Json
    if ($healthResponse.StatusCode -eq 200 -and $health.service -eq 'powercommscada-server') {
        Write-Host '[PowerCommSCADA] The local server is already running.'
        Write-Host "[PowerCommSCADA] Login page: $baseUrl/login"
        exit 0
    }
} catch {
    # No healthy local instance was found; continue with normal startup.
}

$mysqlSettingsPath = Join-Path $repositoryRoot 'config\local\mysql-test.ps1'
$serverCandidates = @()
foreach ($presetName in @('windows')) {
    foreach ($configuration in @('Release', 'Debug')) {
        $serverCandidates += Join-Path $repositoryRoot ".build\$presetName\server\app\$configuration\powercommscada-server.exe"
    }
}
$sqlPluginPath = Join-Path $repositoryRoot '.build\qsqlmysql-install\plugins'

if (-not (Test-Path -LiteralPath $mysqlSettingsPath -PathType Leaf)) {
    throw "Missing local MySQL settings: $mysqlSettingsPath"
}

if (-not (Test-Path -LiteralPath $serverConfigPath -PathType Leaf)) {
    throw "Missing local server configuration: $serverConfigPath"
}

$serverPath = $serverCandidates | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
if (-not $serverPath) {
    throw 'Server executable is missing. Build windows-debug or windows-release before using start-server.bat.'
}

$qtRoot = if ($env:QT_ROOT) { $env:QT_ROOT } else { 'C:\Qt\6.10.3\msvc2022_64' }
$mysqlRoot = if ($env:MYSQL_ROOT) { $env:MYSQL_ROOT } else { 'C:\Program Files\MySQL\MySQL Server 8.0' }
$qtBinPath = Join-Path $qtRoot 'bin'
$mysqlLibraryPath = Join-Path $mysqlRoot 'lib'

foreach ($runtimePath in @($qtBinPath, $mysqlLibraryPath, $sqlPluginPath)) {
    if (-not (Test-Path -LiteralPath $runtimePath -PathType Container)) {
        throw "Required runtime directory is missing: $runtimePath"
    }
}

. $mysqlSettingsPath

if (-not $env:POWERCOMMSCADA_IDENTITY_PEPPER_V1) {
    # Local development only. Production deployments must inject their own secret.
    $env:POWERCOMMSCADA_IDENTITY_PEPPER_V1 = 'integration-test-pepper-not-for-production'
}

$env:QT_PLUGIN_PATH = if ($env:QT_PLUGIN_PATH) {
    "$sqlPluginPath;$env:QT_PLUGIN_PATH"
} else {
    $sqlPluginPath
}
$env:PATH = "$qtBinPath;$mysqlLibraryPath;$env:PATH"

Write-Host '[PowerCommSCADA] Starting local server...'
Write-Host "[PowerCommSCADA] Login page: $baseUrl/login"
Write-Host '[PowerCommSCADA] Press Ctrl+C to stop.'
Write-Host ''

& $serverPath -c $serverConfigPath
exit $LASTEXITCODE
