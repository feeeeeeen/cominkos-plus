# Every page of the sample books (sample/) and the made-up test book drawn,
# one CRC per page (epub_sample.exe --hash), vertical and horizontal, with
# Noto Sans JP when fonts/ has it (else LINE Seed JP) and BIZ UDGothic as the
# fallback. Two builds give the same file when their pages are the same.
#   powershell -File test\host\epub_hash.ps1 OUT.txt
param([Parameter(Mandatory = $true)][string]$Out)
$root = Resolve-Path "$PSScriptRoot\..\.."
$exe = "$PSScriptRoot\build\epub_sample.exe"
$src = "$root\components\ui_font\source"
$font = "$root\fonts\Noto_Sans_JP\static\NotoSansJP-Regular.ttf"
$bold = "$root\fonts\Noto_Sans_JP\static\NotoSansJP-Bold.ttf"
if (-not (Test-Path $font)) {
    $font = "$src\LINESeedJP_A_TTF_Rg.ttf"
    $bold = "$src\LINESeedJP_A_TTF_Bd.ttf"
}
$tmp = Join-Path $env:TEMP "epub_hash"
New-Item -ItemType Directory -Force $tmp | Out-Null
& $exe --fixture "$tmp\fixture.epub" | Out-Null
$books = @("$tmp\fixture.epub") + @(Get-ChildItem "$root\sample\*.epub" -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName })
$lines = @()
foreach ($b in $books) {
    foreach ($mode in 'v', 'h') {
        $name = Split-Path $b -Leaf
        $lines += "== $name $mode"
        $lines += & $exe $b $tmp --font $font --bold $bold --fallback "$src\BIZUDGothic-Regular.ttf" --mode $mode --hash |
            Where-Object { $_ -match '^hash ' }
    }
}
[IO.File]::WriteAllLines($Out, $lines)
Write-Output "$($lines.Count) lines -> $Out"
