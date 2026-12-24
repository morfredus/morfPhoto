# morfPhoto

*Lire dans une autre langue : [English](README.md) · **Français** (ce document).*

[![Version](https://img.shields.io/badge/version-0.31.2-blue)](CHANGELOG.md)
![C++](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus)
![Qt](https://img.shields.io/badge/Qt-6-41CD52?logo=qt)
![Build](https://img.shields.io/badge/CMake-3.21+-064F8C?logo=cmake)
![License](https://img.shields.io/badge/License-GPL--3.0--only-blue)

**morfPhoto maintient une base locale qui reflète en permanence l'état réel des
dossiers photo surveillés.** C'est le propriétaire unique des métadonnées photo
dans l'écosystème morfSystem.

C'est un **service permanent** : tant qu'il tourne, il est le propriétaire des
métadonnées photo et les sert en HTTP. Il réconcilie les dossiers configurés - repère
les fichiers nouveaux, modifiés ou disparus, extrait leurs métadonnées avec ExifTool -
**à la demande par défaut**, ou selon une cadence périodique quand `watch.interval_ms`
en définit une. La base n'est pas un export des dossiers : elle en est la
représentation. morfPhoto ne produit **aucune analyse métier** - regroupement,
déduplication et interprétation vivent dans une couche distincte (morfAnalytics).

## Ce qu'il fait

- **Indexe une photothèque locale.** Les racines configurées sont parcourues
  récursivement ; le triplet `(chemin, taille, mtime)` décide seul de ce qui doit
  être retraité (pas de hash complet).
- **Extrait l'EXIF via ExifTool** (`QProcess`, mode persistant `-stay_open`) et
  stocke les valeurs **brutes** : 49, 50 et 51 mm restent 49, 50 et 51 ; un RAW et
  son JPEG sont deux lignes distinctes. La vitesse est gardée en `1/250` et en
  secondes.
- **La cadence se règle depuis un client** : PhotoHub (bouton « Fréquence… ») et morfAnalytics (Photo, onglet Configuration) la règlent, ou la coupent, par `POST /api/v1/settings`. Le réglage est gardé dans le dossier d'état du service (`photo-settings.json`) : il vaut de la même façon sur tout système où morfPhoto tourne, survit au redémarrage et prime sur le fichier de configuration jusqu'à son retour en arrière (`null`). Valeurs admises : `0` ou de 1 minute à 7 jours.
- **Indexe à la demande par défaut** : `watch.interval_ms` vaut `0` par défaut, donc
  aucune passe de fond - la base n'est mise à jour que sur demande (bouton PhotoHub ou
  `POST /api/v1/index`), sans aucune pression de fond sur la machine. Mettre une cadence
  positive pour réactiver une réconciliation périodique : `1800000` (30 min) convient à
  une machine toujours allumée, comme un Pi (une passe sur 26 000 photos coûte une à deux
  minutes de parcours de l'arbre, 69 s mesurées sur pi4fred en SMB avec l'ancien indexeur, et ne relit que ce qui a changé ; une passe
  interrompue par un redémarrage ou une source éteinte reprend là où elle s'est arrêtée),
  `86400000` une fois par jour pour une machine modeste. Une seule passe à la fois - une demande concurrente est refusée, jamais
  empilée.
- **Ne détruit jamais implicitement** : un fichier disparu est marqué absent ;
  retirer un dossier est un retrait doux qui conserve son historique. La suppression
  définitive existe (`POST /api/v1/purge`, par dossier, dossiers non surveillés, année, boîtier ou totale),
  mais elle reste un geste **explicite** et confirmé, jamais automatique.
- **Gère les supports amovibles** (CD/DVD, disques d'archive). Une sélection déclarée
  amovible n'a **jamais** ses photos marquées disparues quand le support est absent -
  même si le point de montage est resté présent mais vide (le piège d'un CD éjecté).
  Les photos gravées restent donc dans la base et dans morfAnalytics, support retiré et
  après un redémarrage. Un nom de volume optionnel aide à reconnaître le disque.
- **Sépare l'analyse de la conservation** : une sélection peut être sortie des analyses
  (`analytics_excluded`) sans que ses données soient effacées - réversible à tout moment.
- **Tolère la disparition d'une source distante** : une racine peut être un montage
  réseau (SMB/CIFS, NFS...) qui devient injoignable en pleine passe. morfPhoto ne
  confond pas absence de source et suppression : il ne marque un fichier disparu que
  si sa racine a été parcourue jusqu'au bout de façon fiable. Sinon la passe est
  interrompue proprement (`last_run.state = interrupted`), les fichiers déjà indexés
  restent acquis, et une passe ultérieure reprend au retour de la source. Le délai
  des sondes d'accessibilité est réglable (`watch.availability_timeout_ms`).
- **Expose une API HTTP stable** et s'annonce sur le réseau local avec morfBeacon
  et la capacité `photo_index`.

## Contrat HTTP (`/api/v1`)

```
GET  /status                     diagnostic riche (compatible morfBeacon)
GET  /healthz                    vivant ?
GET  /api/v1/photos              liste paginée + filtrée (year, camera, lens, type, folder, directory, state)
GET  /api/v1/photos/{id}         une fiche
GET  /api/v1/photos/summary      compteurs globaux
GET  /api/v1/photos/cameras|lenses|focals|years
POST /api/v1/index               déclenche une passe (async) : {"mode":"incremental|full"}
POST /api/v1/analysis            moteur d'analyse (Sillage) : une requête JSON de son contrat, une réponse JSON (lecture seule)
GET|POST /api/v1/settings        cadence de l'indexation automatique : {"watch":{"interval_ms":N}}, 0 = coupée, null = retour à la configuration
GET  /api/v1/index/status        état d'indexation + dernière passe
                                 (progress.phase, files_seen, files_total, files_total_final, percent ;
                                  percent s'adapte tant que files_total_final est faux)
GET  /api/v1/folders             sélections surveillées ; ?check_disk=1 ajoute "gone" (disparu du disque)
GET  /api/v1/photos/unreadable   fichiers illisibles (?limit=)
POST /api/v1/folders             déclare une sélection (403 hors d'une racine autorisée) ; champs optionnels removable, volume_label
PATCH  /api/v1/folders/{id}      modifie enabled, removable, volume_label, analytics_excluded (sous-ensemble libre)
DELETE /api/v1/folders/{id}      retrait doux (historique conservé)
GET  /api/v1/contexts            répertoires + contexte photographique (filtre ?status=qualified|unqualified|invalid)
GET  /api/v1/context             contexte d'un répertoire (?directory=...) ; unqualified si aucun .morfphoto.json valide
PUT  /api/v1/context             écrit .morfphoto.json : {directory, context, subject, motif?, description?} (context+subject obligatoires)
DELETE /api/v1/context           retire .morfphoto.json (?directory=...) : le dossier redevient non qualifié
GET  /api/v1/thumbnail           vignette de grille image/jpeg d'un fichier (?path=...), 400 px max ; JPEG lu directement, RAW via son aperçu embarqué (exiftool) ; gardée sur disque
GET  /api/v1/library             bibliothèque photo : photos + versions (note, rejet, étiquettes, mots-clés, retouchée), filtrable, `page`/`page_size` ou `cursor` ; ETag/304 ; éteinte sans `sidecars.providers`
GET  /api/v1/library/{id}        une photo de la bibliothèque (aussi `?ids=1,2,3`)
GET  /api/v1/library/facets      comptes par valeur de filtre, chaque liste calculée avec tous les filtres sauf le sien
GET  /api/v1/library/subfolders  sous-dossiers directs (?folder_path=...) et leur nombre de photos
GET  /api/v1/library/sidecars    rapport : fournisseurs actifs, photos par fournisseur, sidecars illisibles
GET  /api/v1/library/sidecars/unreadable   sidecars illisibles : nom et chemin serveur (?limit=, defaut 1000, max 5000)
GET  /api/v1/photos/dataset?with=library,gps   export d'analyse plus les colonnes de la bibliothèque (une ligne par photo) et/ou la position (`gps`)
GET  /api/v1/roots               racines autorisées (config + montages SMB validés)
GET  /api/v1/sources             sources SMB poussées (+ mounted, reachable)
GET  /api/v1/sources/ready       helper privilégié démarrable
POST /api/v1/sources             monte un partage Windows sous /mnt/photos_<hostname>
POST /api/v1/purge               suppression DÉFINITIVE : {"scope":"folder|removed|year|camera|all","value":...}
```

Les racines autorisées sont déclarées dans la configuration ; les sélections
gérées par l'API restent toujours à l'intérieur.

### Clé d'API (optionnelle)

Par défaut l'API est ouverte, comme depuis toujours. Pour la protéger, renseigner `api_key`
dans `morfphoto.json` (ou la variable d'environnement `MORFPHOTO_API_KEY`, prioritaire) :
chaque requête `/api/` doit alors porter `Authorization: Bearer <clé>`, sinon elle reçoit
`401`. `/healthz`, `/status` et `/modules` restent ouverts pour que la supervision du parc
continue de fonctionner ; `/status` n'indique que `api_key_required` (jamais la clé). Générer
une clé : `openssl rand -hex 32`. Les clients de l'API doivent recevoir la clé : PhotoHub la
demande (Fichier > Clé d'API) et la garde chiffrée sur le compte Windows ; morfAnalytics (0.80.0 et suivantes) la prend dans son module `photo`
(`api_key` ou `api_keys`).

### Bibliothèque photo (optionnelle, en lecture seule)

À côté de l'EXIF, les logiciels laissent leur propre couche près des images : note en étoiles,
rejet, étiquettes de couleur, mots-clés, titre, « retouchée ou non », versions. morfPhoto peut la
lire, selon le contrat `morfphoto-library/1` (dépôt morfSystem,
`docs/CONTRAT-BIBLIOTHEQUE-PHOTO.md`). Elle est **éteinte par défaut** ; nommer au moins un
fournisseur l'allume :

```json
"sidecars": { "providers": ["darktable", "xmp", "dxo", "lightcraft"] }
```

- `darktable` : `photo.ext.xmp` et `photo_NN.ext.xmp` (les copies virtuelles deviennent des versions).
- `xmp` : XMP générique (Lightroom et Camera Raw, Bridge, digiKam, XnView...), `photo.xmp` ou
  `photo.ext.xmp`, partagé par un RAW et son JPEG.
- `dxo` : DxO PhotoLab (`photo.ext.dop`, un fichier texte de tables imbriquées) : note, mots-clés, position et mention de droits.
  « Retouchée » reste inconnu (PhotoLab écrit un `.dop` dès qu'on ouvre une image, avec des corrections automatiques déjà
  appliquées) et les copies virtuelles ne sont pas encore lues.
- `lightcraft` : le `lc:flag` que Lightcraft écrit dans le même `.xmp` que darktable : `pick` est une photo retenue (`picked: true`), `none` aucun drapeau (`false`) et `reject` une photo rejetée
  (`rejected: true`). Toute autre valeur reste inconnue, et `lc:settings` n'est pas lu. L'activer à côté de `darktable` : le drapeau est attribué à `lightcraft`.
- `file` : l'XMP embarqué dans l'image elle-même (lu par ExifTool), toujours en dernier.

L'ordre de la liste est l'ordre de priorité et chaque champ se résout séparément : le premier
fournisseur qui a une valeur l'emporte. Deux champs font exception et suivent « un seul suffit » : **retouchée** et **rejetée**
sont vraies dès qu'un fournisseur le dit (un rejet fait dans un logiciel est un geste qu'un autre logiciel ne sait pas défaire). L'EXIF de l'image reste l'autorité sur la prise de vue ;
les sidecars ne la remplacent jamais. Une valeur inconnue vaut `null`, jamais une valeur par
défaut (une note absente n'est pas 0 étoile). morfPhoto n'écrit jamais un sidecar. L'activer relit
chaque photo une fois ; une passe suivante ne relit que les photos dont les sidecars ont changé.
Capture One, RawTherapee et ON1 ne sont pas encore lus. Une version porte `picked` (vrai, faux ou `null`) et `/library` filtre sur `?picked=true|false`.

`/library` se pagine avec `cursor` (le champ `next` de la page précédente) plutôt que `page` quand le catalogue peut changer entre deux lectures : aucune photo n'est sautée ni répétée. `/library` et `photos/dataset?with=library` portent un `ETag` (la révision du catalogue, nouvelle après chaque passe d'indexation et chaque écriture) ; un client qui le renvoie dans `If-None-Match` reçoit `304` sans que le serveur ait rien calculé.

## Compiler

Nécessite **Qt 6** (Core, Network, Sql, Concurrent) et, à l'exécution, **ExifTool** et le
**pilote SQLite de Qt** (`libqt6sql6-sqlite` sous Debian : le `.deb` l'installe, une installation
depuis les sources l'exige à la main ; sans lui l'index échoue avec « Driver not loaded »).
morfBeacon est vendoré dans `third_party/morf/beacon`.

**ExifTool est une dépendance d'exécution obligatoire**, et `service.py` ne
l'installe pas (c'est un paquet système, pas un produit de la compilation). Sans
lui, le service tourne quand même et indexe les fichiers, mais chaque extraction de
métadonnées échoue et les colonnes EXIF restent vides (aucun boîtier, objectif ni
année). L'installer depuis la distribution :

```sh
sudo apt install libimage-exiftool-perl   # Debian, Ubuntu, Raspberry Pi OS
```

Sous Windows, installer ExifTool puis placer `exiftool.exe` dans le `PATH`, ou
pointer `modules[].exiftool.binary` de la configuration sur son chemin complet. Une
fois installé, `GET /api/v1/index/status` renvoie `exiftool.available: true` ; s'il
manque, le même endpoint le signale dans `last_error`.

```sh
cmake --preset mingw        # ou linux / linux-arm64
cmake --build --preset mingw
```

## Lancer

```sh
./build-mingw/service/morfphoto.exe --config config/morfphoto.json
curl http://127.0.0.1:8793/api/v1/photos/summary
```

## Installer en service

```sh
# Toutes plateformes : Linux, Windows, Raspberry Pi
sudo ./service.py install      # compile si besoin, installe, démarre
sudo ./service.py update       # recompile, remplace le binaire, redémarre
sudo ./service.py uninstall    # désinscrit, en conservant votre configuration
./service.py status            # ce que le système en dit
```

Le déploiement est vendoré dans `third_party/morf/morfdeploy` ; resynchroniser les
copies vendorées avec `scripts/sync-morf.sh`.

Pour **redéployer la configuration** vers `/etc/morfsystem/morfphoto/` après l'avoir
modifiée (une racine, `watch.interval_ms`, le chemin d'ExifTool...), sans tout
recompiler, utiliser la commande unifiée du parc (sauvegarde horodatée, puis
redémarre ; Linux comme Windows) :

```sh
sudo ./service.py config push --force     # ou, depuis la racine du parc : morf config deploy morfPhoto
```

Contrairement à `service.py update` (qui n'ajoute que les clés manquantes, sans jamais
écraser), `config push` remplace le fichier déployé par celui du dépôt - garder un vrai
`config/morfphoto.json` dans le clone, avec ses racines, comme référence déployée.
(Sans mode, `service.py config` n'ajoute que les clés d'une nouvelle version en gardant
vos réglages.)

## Intégration continue

Des workflows GitHub Actions vivent dans `.github/workflows/` (générés par le script morfTools
`gen-ci-workflows.py`) :

- **`ci.yml`** : à chaque push sur une branche (donc au merge vers `main`), sur un tag `v*` dont
  le commit n'a pas encore de run réussi, et sur les pull requests de forks, compile et lance les tests sous
  Ubuntu 24.04 (Qt 6.4), Linux arm64 et Windows (MSYS2 UCRT64). Les changements de documentation seule l'ignorent et un run périmé est annulé
  par un commit plus récent.
- **`packages.yml`** : sur les mêmes déclencheurs ou en lancement manuel (*Actions > Packages >
  Run workflow*), construit le `.deb` amd64, le `.deb` arm64 et les paquets Windows. Les paquets sont des artefacts du workflow conservés
  14 jours ; les releases sont publiées par l'outillage morfSystem, qui télécharge les paquets du run
  du commit publié et ne les compile jamais en local.

## Licence

GPL-3.0-only - © 2026 morfredus (Frédéric Biron).
