# Builds zc-eval.exe inside a 0c (0c-biggo/0c-ime) checkout without changing it: go build -overlay maps main.go to
# cmd\zz-pkeval\main.go and evalseed.go.txt to core\session\zz_evalseed.go, both paths that do not exist in 0c's tree.
# Usage: build.ps1 -Source <0c checkout> -Out <directory for zc-eval.exe>
# Running it also needs a 0c release package (assets\data, models\select) and a Python with numpy and onnxruntime.
param([Parameter(Mandatory)][string]$Source, [Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$Source = (Resolve-Path $Source).Path
New-Item -ItemType Directory -Force $Out | Out-Null
$overlay = @{ Replace = @{
  "$Source\cmd\zz-pkeval\main.go" = "$PSScriptRoot\main.go"
  "$Source\cmd\zz-pkeval\priority_windows.go" = "$PSScriptRoot\priority_windows.go"
  "$Source\core\session\zz_evalseed.go" = "$PSScriptRoot\evalseed.go.txt" } } | ConvertTo-Json
Set-Content "$Out\overlay.json" $overlay -Encoding utf8NoBOM
Push-Location $Source
try { go build -trimpath -overlay "$Out\overlay.json" -o "$Out\zc-eval.exe" ./cmd/zz-pkeval } finally { Pop-Location }
if ($LASTEXITCODE) { throw 'go build failed' }
if (git -C $Source status --porcelain) { throw 'the 0c checkout has changes' }
"built $Out\zc-eval.exe from $(git -C $Source describe --tags)"
