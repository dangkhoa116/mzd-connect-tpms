param(
    [Parameter(Mandatory=$true)]
    [ValidatePattern('^COM[0-9]+$')][string]$Port,
    [string]$Cli = 'C:\work\mazda\work\tools\arduino-cli.exe'
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Cli)) {
    $Cli = (Get-Command arduino-cli -ErrorAction Stop).Source
}
$bins = Join-Path $PSScriptRoot 'firmware'
$sketch = Join-Path $PSScriptRoot 'source\c3_tpms_simulator'
if (-not (Test-Path -LiteralPath (Join-Path $bins 'c3_tpms_simulator.ino.bin'))) {
    throw 'Missing firmware directory. Extract the whole ZIP first.'
}
Write-Host "Uploading synthetic TPMS firmware to $Port. Existing board firmware will be replaced."
& $Cli upload $sketch --port $Port --fqbn 'esp32:esp32:esp32c3:CDCOnBoot=cdc,FlashMode=dio,FlashFreq=40,FlashSize=4M' --input-dir $bins --verify
if ($LASTEXITCODE -ne 0) { throw 'Upload failed. See BOOT/RESET instructions in README-VI.md.' }
Write-Host 'Upload complete. Press RESET/reconnect USB. Default mode ICAR; saved previous mode is retained.'
