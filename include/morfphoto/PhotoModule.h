/*
 * morfPhoto
 * Copyright (C) 2026 morfredus
 * SPDX-License-Identifier: GPL-3.0-only
 */

#pragma once
#include "morfphoto/IModule.h"
#include "morfphoto/Indexer.h"
#include "morfphoto/SillageIndex.h"
#include "morfphoto/SourceManager.h"
#include "morfphoto/ThumbnailCache.h"
#include <memory>
#include <atomic>

#include <QJsonObject>
#include <QJsonArray>
#include <QStringList>
#include <QVariantMap>
#include <QVector>
#include <QMutex>
#include <QFuture>

class QTimer;

// -----------------------------------------------------------------------------
// PhotoModule : LE module métier de morfPhoto. Il assemble tout le domaine et
// maintient en permanence une base qui représente l'état réel des dossiers
// surveillés. C'est un service permanent : tant qu'il tourne, il réconcilie.
//
// Threads :
//   - les LECTURES (API HTTP) et la gestion des dossiers passent par une
//     connexion SQLite propre au thread principal (m_readRepo) ;
//   - chaque PASSE d'indexation s'exécute sur un thread du pool (QtConcurrent)
//     avec SA PROPRE connexion et SON PROPRE process ExifTool. SQLite en WAL
//     laisse une passe écrire pendant que l'API lit.
//
// Garde « une seule passe à la fois » : un drapeau protégé par mutex. Une
// nouvelle demande pendant une passe est refusée (« already_running »), jamais
// mise en file. Le watcher périodique passe alors simplement son tour.
// -----------------------------------------------------------------------------
namespace morfphoto {

class PhotoRepository;

class PhotoModule : public IModule {
    Q_OBJECT
public:
    PhotoModule(const QString& id, const QJsonObject& params, QObject* parent = nullptr);
    ~PhotoModule() override;

    bool start() override;
    void stop() override;
    QJsonObject statusJson() const override;
    // Activite en cours (contrat `activity/1`) : { type:"indexation", ... } pendant
    // une passe, objet vide sinon. Lu en temps reel par morfMonitor via /status.
    QJsonObject activityJson() const override;

    // --- Lectures (API HTTP, thread principal) ---
    QJsonObject summary() const;
    QJsonObject listPhotos(const QVariantMap& filters, int page, int pageSize) const;
    // Echantillon representatif d'un dossier (chemins repartis + dedupliques RAW/JPEG),
    // pour l'apercu de qualification. Voir PhotoRepository::directorySample.
    QStringList directorySample(const QString& directory, int count) const;
    QJsonObject getPhoto(int fileId, bool* found) const;
    QJsonArray  cameras() const;
    QJsonArray  lenses() const;
    QJsonArray  focals() const;
    QJsonArray  years() const;
    QJsonObject indexStatus() const;

    // Cadence de l'indexation automatique, reglable a chaud. La valeur du fichier de configuration
    // (lecture seule) est le defaut ; un reglage fait depuis un client est garde dans le dossier
    // d'etat du service (photo-settings.json), donc le meme sur tout systeme ou morfPhoto tourne.
    // 0 = automatique coupe (a la demande seulement). `interval` nul = revenir a la configuration.
    static constexpr int kMinWatchMs = 60000;        // 1 minute
    static constexpr int kMaxWatchMs = 604800000;    // 7 jours
    QJsonObject watchSettings() const;
    bool setWatchInterval(const QVariant& interval, QString* error);
    // Export compact des photos presentes pour la couche d'analyse (morfAnalytics).
    // `withLibrary` : ajoute les colonnes de la bibliotheque (contrat morfphoto-library/1).
    QJsonObject photoDataset(bool withLibrary = false, bool withGps = false) const;
    // Analyses servies par le moteur Sillage (POST /api/v1/analysis) : requete JSON -> reponse JSON.
    QByteArray analysis(const QByteArray& request) { return m_analysis.call(request, m_dbPath, catalogRevision(), libraryEnabled()); }

    // --- Bibliotheque (contrat morfphoto-library/1) : eteinte tant qu'aucun fournisseur
    // de sidecars n'est configure (`sidecars.providers`). ---
    // Revision du catalogue : chaine opaque qui change des que ce que l'API renvoie peut avoir
    // change (fin de passe, ecriture par l'API). Sert d'ETag : un client qui la connait ne
    // retelecharge rien tant qu'elle est la meme (304). Nouvelle a chaque demarrage.
    QString catalogRevision() const;
    void bumpCatalogRevision() { m_revisionCounter.fetch_add(1, std::memory_order_relaxed); }
    bool libraryEnabled() const { return !m_libraryProviders.isEmpty(); }
    QStringList libraryProviders() const { return m_libraryProviders; }
    QJsonObject libraryPhoto(int fileId, bool* found) const;
    QJsonArray  libraryPhotos(const QVector<int>& ids) const;
    // `cursor` non vide : pagination par curseur (stable quand le catalogue change pendant la
    // lecture) ; *cursorValid passe a false si le curseur est illisible.
    QJsonObject libraryList(const LibraryFilter& f, int page, int pageSize, bool skipTotal,
                            const QString& cursor = {}, bool* cursorValid = nullptr) const;
    QJsonObject libraryFacets(const LibraryFilter& f) const;
    QJsonObject librarySubfolders(const QString& folder) const;
    QJsonObject librarySidecars() const;
    QJsonObject libraryUnreadableSidecars(int limit) const;

    // --- Contexte photographique par répertoire (morfphoto-context/2) ---
    // Lectures : la liste des répertoires + leur contexte (écran de qualification
    // PhotoHub), et le contexte d'un répertoire précis. `status` : ""=tous, sinon
    // "qualified" | "unqualified" | "invalid".
    QJsonArray  listContexts(const QString& status) const;
    QJsonObject getContext(const QString& directory) const;
    // Vignette JPEG de grille d'un fichier (400 px max). Sert l'apercu des clients
    // (PhotoHub). Un JPEG est reduit directement, un RAW passe par son apercu embarque
    // (exiftool) ; le resultat est garde dans le cache disque. Valide que `path` est sous
    // une racine autorisee et pointe un fichier existant. *ok=false + retour vide si
    // indisponible.
    QByteArray  thumbnail(const QString& path, bool* ok) const;
    // Écriture (morfPhoto est l'UNIQUE écrivain de `.morfphoto.json`). `context` et
    // `subject` sont OBLIGATOIRES et doivent appartenir au vocabulaire gelé. Écrit le
    // fichier disque (atomique) puis met à jour la projection. false + *error si le
    // répertoire est hors racine, inconnu, ou si les valeurs sont invalides. *out reçoit
    // le contexte stocké.
    bool putContext(const QString& directory, const QString& context, const QString& subject,
                    const QVariant& motif, const QVariant& description,
                    QJsonObject* out, QString* error);
    // Retire `.morfphoto.json` du répertoire (redevient non qualifié). false + *error si
    // hors racine ou si la suppression échoue.
    bool deleteContext(const QString& directory, QJsonObject* out, QString* error);

    // --- Dossiers (thread principal) ---
    // `checkDisk` ajoute `gone` (dossier disparu du disque) : sonde le disque, a la demande.
    QJsonArray  listFolders(bool checkDisk = false) const;
    QJsonObject listUnreadable(int limit) const;   // fichiers qu'ExifTool n'a pas pu lire
    // Racines AUTORISEES (perimetre defini par la config) : PhotoHub les affiche
    // pour guider l'utilisateur, qui ne peut declarer qu'a l'interieur.
    QJsonArray  allowedRoots() const;

    // --- Sources SMB poussees (bouton « Envoyer la config » de PhotoHub) ---
    // Monte un partage distant sous /mnt/photos_<hostname> via le helper, valide
    // le CIFS, persiste fstab + racine, puis (si le JSON a change) programme un
    // redemarrage. false + *error si une etape obligatoire echoue.
    bool        addSource(const QString& host, const QString& share, const QString& username,
                          const QString& password, const QString& hostname, bool writable,
                          QJsonObject* out, QString* error);
    // Sources connues, chacune annotee `mounted`.
    QJsonArray  listSources() const;

    // Verifie que le helper privilegie est present, traversable et demarrable
    // (verbe `probe`) AVANT d'accepter un mot de passe SMB.
    bool        helperReady(QJsonObject* out, QString* error) const;
    // Ajoute une sélection. Refuse (false + *error) si hors racine autorisée.
    // `removable` : le dossier vit sur un support amovible (archive), son absence ne
    // vaudra jamais suppression. `volumeLabel` : nom du support (QVariant vide = aucun).
    bool addFolder(const QString& path, const QVariant& label, bool recursive,
                   bool removable, const QVariant& volumeLabel,
                   QJsonObject* out, QString* error);
    bool setFolderEnabled(int folderId, bool enabled, QJsonObject* out); // false si absent
    // Règle le support amovible (drapeau + libellé) d'une sélection. false si absent.
    bool setFolderMedia(int folderId, bool removable, const QVariant& volumeLabel, QJsonObject* out);
    // Sort/réintègre une sélection des analyses sans effacer ses données. false si absent.
    bool setFolderAnalyticsExcluded(int folderId, bool excluded, QJsonObject* out);
    bool removeFolder(int folderId);                                     // false si absent
    // Restaure un dossier retiré (retrait doux) : il redevient surveillé et une
    // passe le ravive. false si l'id est inconnu.
    bool restoreFolder(int folderId, QJsonObject* out);

    // Purge DÉFINITIVE (irréversible, distincte du retrait doux) selon une portée :
    //   scope="folder" (value = id), "year" (value = année), "camera" (value = nom),
    //   "all" (value ignorée). Retourne { deleted, scope } ou { error } si portée
    //   inconnue / valeur invalide.
    QJsonObject purge(const QString& scope, const QVariant& value);

    // --- Indexation ---
    // Déclenche une passe ASYNCHRONE. Retourne { accepted, state, started_at }.
    QJsonObject triggerIndex(IndexMode mode, const QVector<int>& folderIds, const QString& trigger);

private:
    void reconcileRoots();
    void doPass(IndexMode mode, QVector<int> folderIds, QString trigger); // thread du pool
    QString matchingRoot(const QString& path) const;
    QJsonObject observableState() const;
    // Declare une indexation TERMINEE a morfAnalytics (historique), best-effort et
    // jamais bloquant : contrat `activity/1` §6. URL d'ingestion lue dans
    // l'environnement (MORFANALYTICS_ACTIVITY_URL) ou le fichier admin partage
    // /etc/morfsystem/monitor-activity-url. Aucune source => rien n'est emis.
    // Appelee depuis le thread de passe, apres la fin de l'indexation.
    void reportIndexActivity(qint64 startEpoch, qint64 filesSeen,
                             int foldersTotal, const QString& error) const;

    // Configuration (lue depuis les params du module).
    QString     m_dbPath;
    AnalysisEngine m_analysis;
    QStringList m_roots;
    // Sources SMB poussees par PhotoHub : leurs points de montage completent
    // m_roots. Persistees dans l'etat, jamais le mot de passe (voir SourceManager).
    SourceManager m_sourceManager{QStringLiteral("morfphoto")};
    QString     m_exiftoolBinary;
    bool        m_stayOpen = true;
    bool        m_sillageIndexer = true;        // moteur d'indexation (reglage "indexer")
    std::atomic<bool> m_stopRequested{false};   // arret du service : le moteur s'interrompt
    // Cadence de la réconciliation automatique. Défaut : 0 => passe automatique
    // DÉSACTIVÉE, indexation UNIQUEMENT à la demande (API /index ou bouton PhotoHub).
    // C'est le mode qui ne met AUCUNE pression de fond sur la machine - le choix par
    // défaut. Une valeur positive réactive une passe périodique (ex. 86400000 = une
    // fois par jour) ; attention, une passe re-parcourt et `stat` tout l'arbre
    // surveillé plus une sonde par racine, coûteux surtout sur un montage réseau.
    std::atomic<int> m_intervalMs{0};   // 0 = à la demande uniquement (défaut) ; modifiable à chaud
    int         m_configIntervalMs = 0; // valeur du fichier de configuration (défaut quand aucun réglage client)
    bool        m_intervalOverridden = false;
    QString     settingsPath() const;
    void        applyWatchTimer();      // fil du module : (re)crée, règle ou arrête la minuterie
    // Délai borné des sondes d'accessibilité d'une racine (montages distants) :
    // au-delà, la racine est déclarée indisponible plutôt que de rester figé.
    int         m_probeTimeoutMs = 5000;
    // Fournisseurs de sidecars actifs, par ordre de priorite (config `sidecars.providers`).
    // Vide = bibliotheque eteinte : indexation et API exactement comme avant.
    QStringList m_libraryProviders;
    // Revision du catalogue (ETag) : horodatage de demarrage + compteur incremente a chaque
    // fin de passe et a chaque ecriture de l'API.
    qint64 m_revisionEpoch = 0;
    std::atomic<qint64> m_revisionCounter{0};

    // Cache disque des vignettes de grille (400 px). Nul si `thumbnails.cache` est
    // desactive : les vignettes sont alors produites a chaque demande, comme avant.
    std::unique_ptr<ThumbnailCache> m_thumbCache;

    // Prérequis ExifTool, sondé une fois au démarrage. Sans lui, les fichiers sont
    // indexés mais l'extraction EXIF échoue en silence : on le rend explicite.
    bool        m_exiftoolReady = false;
    QString     m_exiftoolDetail;        // version si prêt, sinon cause de l'échec

    PhotoRepository* m_readRepo = nullptr;  // connexion du thread principal
    QTimer*          m_watchTimer = nullptr;

    // Cache du resume (thread HTTP uniquement) : voir PhotoModule::summary().
    mutable QJsonObject m_summaryCache;
    mutable qint64      m_summaryAtMs = 0;
    mutable QMutex m_stateMutex;         // protège le drapeau et l'état observable
    bool           m_indexing = false;
    QString        m_startedAt;          // ISO UTC, lisible (API existante)
    qint64         m_startedAtEpoch = 0; // meme instant en epoch s (contrat activity)
    QString        m_lastError;
    int            m_passCounter = 0;
    QFuture<void>  m_pass;

    // Progression de la passe en cours, alimentée par le callback de l'Indexer
    // (thread de passe) et lue par observableState() (thread HTTP) : sous m_stateMutex.
    int     m_progFoldersTotal = 0;
    int     m_progFoldersDone  = 0;
    qint64  m_progFilesSeen    = 0;
    qint64  m_progFilesTotal   = -1;
    bool    m_progFilesTotalFinal = false;
    // Echantillons (ms depuis le debut de la passe, fichiers vus) de la derniere minute : l'allure
    // recente donne le temps restant (une zone deja lue passe vite, une zone a lire est lente).
    QVector<QPair<qint64, qint64>> m_etaSamples;
    qint64  m_etaStartMs = 0;
    void recordEtaSample();   // a appeler sous m_stateMutex, apres mise a jour de m_progFilesSeen
    QString m_progPhase;
    QString m_progCurrentFolder;
    int     m_lastFoldersTotal = 0;
    bool           m_started = false;
};

} // namespace morfphoto
