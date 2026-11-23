# check_fused.ps1 - is the InputFusion layer linked into this dll?
#
# Used by build_all_full_v3.bat:
#   powershell -NoProfile -ExecutionPolicy Bypass -File check_fused.ps1 -Path <dll>
#
# Prints exactly one line:
#   FUSED <bytes>    the dll carries the fusion layer
#   PLAIN <bytes>    it does not (expected for the stub forwarder)
#
# The layer logs through bytestrings such as "InputFusion version ..." and
# "InputFusion.ini", so a plain substring scan over the raw file is enough.
# Reading the file as Latin-1 keeps every byte in place while giving us a
# string object, which is far faster than walking the byte array in PowerShell.

param(
    [Parameter(Mandatory = $true)]
    [string] $Path
)

if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
    Write-Output "MISSING 0"
    exit 1
}

$size = (Get-Item -LiteralPath $Path).Length
$bytes = [System.IO.File]::ReadAllBytes($Path)

# Latin-1 maps every byte 0x00-0xFF to one char, so no data is lost or shifted.
$text = [System.Text.Encoding]::GetEncoding(28591).GetString($bytes)

$fused = $text.Contains("InputFusion")

if ($fused) {
    Write-Output "FUSED $size"
} else {
    Write-Output "PLAIN $size"
}
