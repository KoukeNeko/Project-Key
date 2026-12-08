# Builds sj-commit.exe against a 善解 checkout whose data\lm holds the models its data\*.sha256 files pin.
# Usage: build.ps1 -Checkout <善解 checkout> -Out <directory for sj-commit.exe>
# The crate is generated in <Out>\crate so the checkout is not touched; `cli` and `core` are path dependencies on it.
param([Parameter(Mandatory)][string]$Checkout, [Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$Checkout = (Resolve-Path $Checkout).Path
foreach ($f in Get-ChildItem "$Checkout\data\*.sha256") {
  $want, $name = (Get-Content $f.FullName | Select-Object -First 1) -split '\s+\*?', 2
  $got = (Get-FileHash (Join-Path $Checkout $name)).Hash.ToLower()
  if ($got -ne $want) { throw "$name does not match $($f.Name)" }
}
$crate = New-Item -ItemType Directory -Force "$Out\crate"
New-Item -ItemType Directory -Force "$crate\src" | Out-Null
$c = $Checkout -replace '\\', '/'
@"
[package]
name = "sj-commit"
version = "0.0.0"
edition = "2021"

[workspace]

[dependencies]
cli = { path = "$c/cli" }
core = { path = "$c/core" }

[profile.release]
codegen-units = 1
"@ | Set-Content "$crate\Cargo.toml" -Encoding utf8NoBOM
Copy-Item "$PSScriptRoot\main.rs" "$crate\src\main.rs" -Force
cargo build --release --quiet --manifest-path "$crate\Cargo.toml" --target-dir "$Out\target"
if ($LASTEXITCODE) { throw 'cargo build failed' }
Copy-Item "$Out\target\release\sj-commit.exe" "$Out\sj-commit.exe" -Force
if (git -C $Checkout status --porcelain --untracked-files=no) { throw 'the checkout has changes' }
"built $Out\sj-commit.exe from $(git -C $Checkout rev-parse --short HEAD)"
