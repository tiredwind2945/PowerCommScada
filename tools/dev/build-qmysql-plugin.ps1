[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$QtRoot,

    [Parameter(Mandatory = $true)]
    [string]$MySqlRoot,

    [string]$BuildDirectory = "",
    [string]$InstallDirectory = ""
)

$ErrorActionPreference = 'Stop'

$workspace = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$qtRootPath = (Resolve-Path -LiteralPath $QtRoot).Path
$mysqlRootPath = (Resolve-Path -LiteralPath $MySqlRoot).Path

if ([string]::IsNullOrWhiteSpace($BuildDirectory)) {
    $BuildDirectory = Join-Path $workspace '.build\qsqlmysql-plugin'
}
if ([string]::IsNullOrWhiteSpace($InstallDirectory)) {
    $InstallDirectory = Join-Path $workspace '.build\qsqlmysql-install'
}

$qtCmake = Join-Path $qtRootPath 'bin\qt-cmake.bat'
$driverSource = Join-Path (Split-Path $qtRootPath -Parent) 'Src\qtbase\src\plugins\sqldrivers'
$mysqlHeader = Join-Path $mysqlRootPath 'include\mysql.h'
$mysqlLibrary = Join-Path $mysqlRootPath 'lib\libmysql.lib'

foreach ($requiredPath in @($qtCmake, $driverSource, $mysqlHeader, $mysqlLibrary)) {
    if (-not (Test-Path -LiteralPath $requiredPath)) {
        throw "缺少构建 QMYSQL 所需文件：$requiredPath"
    }
}

& $qtCmake `
    -S $driverSource `
    -B $BuildDirectory `
    -G 'Visual Studio 17 2022' `
    -A x64 `
    "-DMySQL_ROOT=$mysqlRootPath" `
    "-DCMAKE_INSTALL_PREFIX=$InstallDirectory" `
    -DFEATURE_sql_mysql=ON `
    -DFEATURE_sql_psql=OFF `
    -DFEATURE_sql_odbc=OFF `
    -DFEATURE_sql_oci=OFF `
    -DFEATURE_sql_db2=OFF `
    -DFEATURE_sql_sqlite=OFF `
    -DFEATURE_sql_ibase=OFF `
    -DFEATURE_sql_mimer=OFF
if ($LASTEXITCODE -ne 0) {
    throw 'QMYSQL 插件配置失败'
}

# Qt 官方 Windows 二进制的 Release ABI 对应此独立驱动工程的 RelWithDebInfo 配置。
& cmake --build $BuildDirectory --config RelWithDebInfo --parallel
if ($LASTEXITCODE -ne 0) {
    throw 'QMYSQL 插件构建失败'
}

& cmake --install $BuildDirectory --config RelWithDebInfo
if ($LASTEXITCODE -ne 0) {
    throw 'QMYSQL 插件安装失败'
}

$plugin = Join-Path $InstallDirectory 'plugins\sqldrivers\qsqlmysql.dll'
if (-not (Test-Path -LiteralPath $plugin)) {
    throw "构建完成但没有找到 QMYSQL 插件：$plugin"
}

Write-Output "QMYSQL 插件：$plugin"
Write-Output '配置 Release 构建前设置：'
Write-Output "  `$env:POWERCOMMSCADA_QT_SQL_PLUGIN_PATH = '$InstallDirectory\plugins'"
Write-Output "  `$env:MYSQL_ROOT = '$mysqlRootPath'"
