# Reruns Project Key 0.16.0 on blind sets A and B (primary and context conditions), each under memrun.py for its peak
# working set, pools A and B, and scores the pool together with the Windows outputs of 善解 and 0c kept in ab\.
# Run from a checkout of the fair-eval-2026-12 branch; see README.md for building projectkey.exe and getting the files.
#
#   run.ps1 -Bin <folder with projectkey.exe> -Models <models-2026-12-10 folder> -Variants <善解 eval\variants.tsv> -Out <folder>
param([Parameter(Mandatory)][string]$Bin, [Parameter(Mandatory)][string]$Models,
      [Parameter(Mandatory)][string]$Variants, [Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$fe = "$root\tools\fair-eval"
$sets = [ordered]@{ a = "$root\tests\fair\fresh-2026-12.tsv"; b = "$root\tests\fair\fresh-2026-12-b.tsv" }
$utf8 = [Text.UTF8Encoding]::new($false)
# One header, then A's rows, then B's rows; this gives the pooled test set its SHA-256 in systems.json.
function Join-AB($a, $b, $to) {
  $rows = @(Get-Content $a -Encoding utf8) + @(Get-Content $b -Encoding utf8 | Select-Object -Skip 1)
  [IO.File]::WriteAllText($to, ($rows -join "`n") + "`n", $utf8)
}
New-Item -ItemType Directory -Force "$Out\ab" | Out-Null
Join-AB $sets.a $sets.b "$Out\ab\testset.tsv"
foreach ($cond in 'primary', 'context') {
  $ctx = @(if ($cond -eq 'context') { '--context' })
  foreach ($set in $sets.Keys) {
    $d = New-Item -ItemType Directory -Force "$Out\$set\$cond"
    python -X utf8 -I "$fe\memrun.py" "$d\projectkey.mem.json" -- `
      python -X utf8 -I "$fe\run.py" projectkey $sets[$set] "$d\projectkey.tsv" --bin "$Bin\projectkey.exe" --models $Models @ctx
    if ($LASTEXITCODE) { throw "run failed: $set $cond" }
  }
  $ab = New-Item -ItemType Directory -Force "$Out\ab\$cond"
  Join-AB "$Out\a\$cond\projectkey.tsv" "$Out\b\$cond\projectkey.tsv" "$ab\projectkey.tsv"
  Copy-Item "$PSScriptRoot\ab\$cond\shanjie.tsv", "$PSScriptRoot\ab\$cond\zeroc.tsv" $ab
  python -X utf8 -I "$fe\score.py" "$Out\ab\testset.tsv" $ab --variants $Variants
  if ($LASTEXITCODE) { throw "scoring failed: $cond" }
}
