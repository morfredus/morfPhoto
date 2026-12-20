#!/usr/bin/env bash
# Resynchronise la copie vendoree du moteur Sillage dans third_party/sillage.
#
# Seul le moteur est copie (core, providers, index, api, third_party), jamais l'application
# Qt ni les tests : morfPhoto s'en sert comme bibliotheque, sans interface.
# Source : SILLAGE_SRC si defini, sinon le depot de production voisin, a defaut le depot de travail.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
BASE="$(cd "$ROOT/../.." && pwd)"

if [ -n "${SILLAGE_SRC:-}" ]; then SRC="$SILLAGE_SRC"
elif [ -d "$BASE/25-Sillage" ]; then SRC="$BASE/25-Sillage"
else SRC="$BASE/25-Sillage_travail"; fi
[ -d "$SRC/core" ] || { echo "!! Source Sillage introuvable : $SRC" >&2; exit 1; }

DST="$ROOT/third_party/sillage"
rm -rf "$DST"; mkdir -p "$DST"
for d in core providers index api third_party; do cp -r "$SRC/$d" "$DST/$d"; done
cp "$SRC/VERSION" "$SRC/LICENSE" "$DST/"
# SQLite vient du systeme (voir cmake/sillage.cmake) : inutile de copier les 9 Mo de l'amalgame.
rm -rf "$DST/third_party/sqlite"
# Un build local resterait dans la copie : le retirer.
find "$DST" -name 'build*' -prune -exec rm -rf {} + 2>/dev/null || true
echo "OK  Sillage  (version $(cat "$DST/VERSION"))  depuis $SRC"
