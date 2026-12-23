param(
    [string]$ToolchainBin
)

$ErrorActionPreference = 'Stop'

if ([string]::IsNullOrWhiteSpace($ToolchainBin)) {
    $gcc = 'avr-gcc.exe'
    $objcopy = 'avr-objcopy.exe'
    $size = 'avr-size.exe'
} else {
    $gcc = Join-Path $ToolchainBin 'avr-gcc.exe'
    $objcopy = Join-Path $ToolchainBin 'avr-objcopy.exe'
    $size = Join-Path $ToolchainBin 'avr-size.exe'
}

$build = Join-Path $PSScriptRoot 'build'
$source = Join-Path $PSScriptRoot 'main.c'
$elf = Join-Path $build 'charger.elf'
$hex = Join-Path $build 'charger.hex'

New-Item -ItemType Directory -Force -Path $build | Out-Null

& $gcc @('-std=gnu11', '-Os', '-Wall', '-Wextra', '-Werror',
    '-mmcu=attiny88', '-DF_CPU=1000000UL',
    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
    '-o', $elf, $source)
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $objcopy -O ihex -R .eeprom $elf $hex
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $size -C --mcu=attiny88 $elf
exit $LASTEXITCODE
