# Phase 0: read-only identity dump of the Mi Home AC module via ESP32 ROM download mode.
# Wiring: probe TXD -> module RXD0, probe RXD -> module TXD0, GND common, GPIO0 held to GND,
#         then power-cycle the module (keep GPIO0 low through the reboot).
param(
    [string]$Port = "COM24",
    [string]$Backup = "m01_backup.bin",
    [int]$FlashSize = 0x400000,
    [switch]$DumpOnly
)

$ErrorActionPreference = "Continue"

function Try-Chip {
    param($Port)
    $out = & python -m esptool --port $Port --connect-attempts 1 chip-id 2>&1 | Out-String
    if ($out -match 'Chip is|Chip type') { return $true, $out }
    return $false, $out
}

$ok, $output = Try-Chip $Port
if (-not $ok) {
    Write-Host "== $Port 上没有 ESP32 响应（不在下载模式，或者线没接对）==" -ForegroundColor Yellow
    Write-Host $output
    exit 1
}
Write-Host "== 下载模式握手成功 ==" -ForegroundColor Green
Write-Host $output

if ($DumpOnly) { exit 0 }

Write-Host "`n== flash-id ==" -ForegroundColor Cyan
& python -m esptool --port $Port flash-id 2>&1 | Out-String | Write-Host

Write-Host "`n== read-mac ==" -ForegroundColor Cyan
& python -m esptool --port $Port read-mac 2>&1 | Out-String | Write-Host

Write-Host "`n== get-security-info (Secure Boot / Flash Encryption 判定点) ==" -ForegroundColor Cyan
& python -m esptool --port $Port get-security-info 2>&1 | Out-String | Write-Host

Write-Host "`n== 全片备份 $FlashSize 字节 -> $Backup ==" -ForegroundColor Cyan
$sw = [Diagnostics.Stopwatch]::StartNew()
& python -m esptool --port $Port --baud 460800 read-flash 0 $FlashSize $Backup 2>&1 | Out-String | Write-Host
$sw.Stop()

if (Test-Path $Backup) {
    $len = (Get-Item $Backup).Length
    Write-Host ("`n== 备份完成: {0} 字节 ({1:N1} MB), 用时 {2:N0}s ==" -f $len, ($len / 1MB), $sw.Elapsed.TotalSeconds) -ForegroundColor Green
    Write-Host ("SHA256: " + (Get-FileHash $Backup -Algorithm SHA256).Hash)
} else {
    Write-Host "`n== 备份失败 ==" -ForegroundColor Red
}
