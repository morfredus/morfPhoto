# Resynchronise la copie vendoree du moteur Sillage dans third_party\sillage.
# Seul le moteur est copie (core, providers, index, api, third_party), jamais l'application Qt ni les tests.
# Source : $env:SILLAGE_SRC si defini, sinon le depot de production voisin, a defaut le depot de travail.
$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..')
$base = Resolve-Path (Join-Path $root '..\..')
if ($env:SILLAGE_SRC) { $src = $env:SILLAGE_SRC }
elseif (Test-Path (Join-Path $base '25-Sillage')) { $src = Join-Path $base '25-Sillage' }
else { $src = Join-Path $base '25-Sillage_travail' }
if (-not (Test-Path (Join-Path $src 'core'))) { throw "Source Sillage introuvable : $src" }

$dst = Join-Path $root 'third_party\sillage'
if (Test-Path $dst) { Remove-Item -Recurse -Force $dst }
New-Item -ItemType Directory -Force $dst | Out-Null
foreach ($d in 'core', 'providers', 'index', 'api', 'third_party') {
    # /XD : un build local ne doit pas etre recopie.
    robocopy (Join-Path $src $d) (Join-Path $dst $d) /E /XD build build-mingw build-app build-mingw-app build-arm64 /NFL /NDL /NJH /NJS /NP | Out-Null
}
# SQLite vient du systeme (voir cmake/sillage.cmake) : inutile de copier les 9 Mo de l'amalgame.
Remove-Item -Recurse -Force (Join-Path $dst 'third_party\sqlite')
Copy-Item (Join-Path $src 'VERSION'), (Join-Path $src 'LICENSE') $dst
Write-Host ("OK  Sillage  (version {0})  depuis {1}" -f (Get-Content (Join-Path $dst 'VERSION') -TotalCount 1), $src)
