/*
 * morfPhoto
 * Copyright (C) 2026 morfredus
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "morfphoto/PhotoRepository.h"
#include <QRegularExpression>
#include <QSet>
#include <QHash>
#include "morfphoto/PhotoSchema.h"

#include <QSqlQuery>
#include <QSqlError>
#include <QSqlRecord>
#include <QJsonDocument>
#include <QJsonValue>
#include <QVariant>
#include <QDateTime>
#include <QFileInfo>
#include <QDir>
#include <QDebug>

#include <utility>

namespace morfphoto {

namespace {

// Exécute une requête préparée avec ses valeurs liées positionnelles. Journalise
// et renvoie false en cas d'échec : une erreur SQL ne s'avale jamais en silence.
bool run(QSqlQuery& q, const QString& sql, const QVariantList& binds = {}) {
    if (!q.prepare(sql)) {
        qWarning() << "morfPhoto SQL prepare:" << q.lastError().text() << sql;
        return false;
    }
    for (const QVariant& b : binds)
        q.addBindValue(b);
    if (!q.exec()) {
        qWarning() << "morfPhoto SQL exec:" << q.lastError().text() << sql;
        return false;
    }
    return true;
}

// Convertit la ligne courante d'une requête en objet JSON. Les NULL deviennent
// des null JSON ; raw_exif (stocké en texte JSON) est rendu comme objet.
QJsonObject rowToJson(const QSqlQuery& q) {
    QJsonObject o;
    const QSqlRecord rec = q.record();
    for (int i = 0; i < rec.count(); ++i) {
        const QString name = rec.fieldName(i);
        const QVariant v = q.value(i);
        if (v.isNull()) {
            // Une colonne NULL doit ressortir en null JSON, pas en "" ni 0.
            o[name] = QJsonValue::Null;
            continue;
        }
        if (name == QLatin1String("raw_exif")) {
            const QJsonDocument d = QJsonDocument::fromJson(v.toString().toUtf8());
            o[name] = d.isObject() ? QJsonValue(d.object()) : QJsonValue::Null;
            continue;
        }
        o[name] = QJsonValue::fromVariant(v);
    }
    return o;
}

// Sérialise les tags bruts pour la colonne raw_exif (NULL si vide).
QVariant rawExifVariant(const ExifData& exif) {
    if (exif.raw.isEmpty())
        return {};
    return QString::fromUtf8(QJsonDocument(exif.raw).toJson(QJsonDocument::Compact));
}

// Fragment SQL : photos ÉLIGIBLES AUX ANALYSES = présentes ET hors d'un dossier
// sorti des analyses (analytics_excluded). Une archive amovible reste « présente »
// support éjecté (jamais marquée disparue), donc analysée par défaut ; l'utilisateur
// peut la sortir explicitement des analyses sans effacer ses données. Chaîne fixe
// interne, jamais construite depuis une entrée client : aucune injection possible.
QString analyzablePredicate() {
    return QStringLiteral(
        "state = 'present' AND folder_id NOT IN "
        "(SELECT id FROM folders WHERE analytics_excluded = 1)");
}

// Empreinte STABLE inter-machines d'une photo, pour le dédoublonnage de la couche
// d'analyse quand plusieurs postes indexent le MÊME fichier (un CD gravé indexé sur
// deux machines, un dossier partagé). Deux copies partagent nom+taille+date de prise,
// donc la même empreinte -- le CHEMIN est exclu à dessein (il varie d'un poste à
// l'autre, montage ou lettre de lecteur différents). FNV-1a 64 bits, rendu en hexa :
// opaque (l'anonymat du dataset est préservé, aucun nom de fichier n'est exposé),
// compact, déterministe (aucune graine aléatoire, contrairement à qHash).
QString fingerprintOf(const QString& filename, qint64 size, const QString& takenAt) {
    const QByteArray key = (filename.toLower() + QLatin1Char('\x1f')
                            + QString::number(size) + QLatin1Char('\x1f') + takenAt).toUtf8();
    quint64 h = 1469598103934665603ULL;               // offset de base FNV-1a 64 bits
    for (const char c : key) {
        h ^= static_cast<unsigned char>(c);
        h *= 1099511628211ULL;                         // nombre premier FNV 64 bits
    }
    return QString::number(h, 16);
}

// Traduction filtre public -> colonne SQL. Liste blanche : aucune autre clé
// n'atteint le SQL, pas d'injection possible par un nom de champ.
QString filterColumn(const QString& key) {
    if (key == QLatin1String("year"))   return QStringLiteral("taken_year");
    if (key == QLatin1String("camera")) return QStringLiteral("camera_model");
    if (key == QLatin1String("lens"))   return QStringLiteral("lens");
    if (key == QLatin1String("type"))   return QStringLiteral("file_type");
    if (key == QLatin1String("folder")) return QStringLiteral("folder_id");
    if (key == QLatin1String("directory")) return QStringLiteral("directory");
    if (key == QLatin1String("state"))  return QStringLiteral("state");
    return {};
}

} // namespace

PhotoRepository::PhotoRepository(QString connectionName)
    : m_connectionName(std::move(connectionName)) {}

PhotoRepository::~PhotoRepository() {
    close();
}

QSqlDatabase PhotoRepository::db() const {
    return QSqlDatabase::database(m_connectionName);
}

bool PhotoRepository::open(const QString& dbPath) {
    // Créer le dossier de la base au besoin (première installation).
    const QFileInfo fi(dbPath);
    QDir().mkpath(fi.absolutePath());

    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE"))) {
        m_openError = QStringLiteral("driver QSQLITE indisponible");
        qWarning() << "morfPhoto:" << m_openError;
        return false;
    }
    QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    database.setDatabaseName(dbPath);
    if (!database.open()) {
        m_openError = database.lastError().text();
        qWarning() << "morfPhoto: ouverture base impossible" << dbPath << m_openError;
        return false;
    }
    // Scoper les PRAGMA : une requête encore active bloquerait le commit des
    // migrations (« SQL statements in progress »). La détruire la finalise.
    {
        QSqlQuery q(database);
        q.exec(QStringLiteral("PRAGMA foreign_keys = ON"));
        // WAL : lectures concurrentes (API) pendant l'écriture (indexation).
        q.exec(QStringLiteral("PRAGMA journal_mode = WAL"));
        // Attendre plutôt qu'échouer si une autre connexion écrit au même moment
        // (l'API et une passe d'indexation ont chacune leur connexion).
        q.exec(QStringLiteral("PRAGMA busy_timeout = 5000"));
    }
    return applyMigrations();
}

void PhotoRepository::close() {
    if (QSqlDatabase::contains(m_connectionName)) {
        {
            QSqlDatabase database = QSqlDatabase::database(m_connectionName);
            if (database.isOpen())
                database.close();
        }
        QSqlDatabase::removeDatabase(m_connectionName);
    }
}

bool PhotoRepository::isOpen() const {
    return QSqlDatabase::contains(m_connectionName) && db().isOpen();
}

bool PhotoRepository::applyMigrations() {
    QSqlDatabase database = db();
    int current = 0;
    {
        // Scoper la lecture : la requête doit être finalisée avant d'ouvrir la
        // transaction, sinon le commit échoue (« SQL statements in progress »).
        QSqlQuery q(database);
        if (!q.exec(QStringLiteral("PRAGMA user_version")) || !q.next()) {
            m_openError = QStringLiteral("user_version: ") + q.lastError().text();
            qWarning() << "morfPhoto: lecture user_version impossible" << q.lastError().text();
            return false;
        }
        current = q.value(0).toInt();
    }
    if (current >= kSchemaVersion)
        return true;

    // Appliquer, dans l'ordre, chaque version de schéma manquante. Chaque version
    // est sa propre transaction scellée par `PRAGMA user_version` : une base en v1
    // reçoit uniquement la v2, sans rejouer la création initiale.
    for (int version = current + 1; version <= kSchemaVersion; ++version) {
        const bool inTx = database.transaction();
        for (const QString& stmt : migrationStatements(version)) {
            QSqlQuery m(database);
            if (!m.exec(stmt)) {
                m_openError = QStringLiteral("migration v%1: %2").arg(version).arg(m.lastError().text());
                qWarning() << "morfPhoto: migration echouee" << version << m.lastError().text() << stmt;
                if (inTx) database.rollback();
                return false;
            }
        }
        // user_version est un entier de PRAGMA (pas de valeur externe) : interpolation sûre.
        { QSqlQuery v(database); v.exec(QStringLiteral("PRAGMA user_version = %1").arg(version)); }
        if (inTx && !database.commit()) {
            m_openError = QStringLiteral("commit v%1: %2").arg(version).arg(database.lastError().text());
            qWarning() << "morfPhoto: commit migration echoue" << version << database.lastError().text();
            return false;
        }
    }
    return true;
}

// --- Dossiers ---------------------------------------------------------------

int PhotoRepository::addFolder(const QString& path, const QString& rootPath,
                               const QVariant& label, bool recursive, bool removable,
                               const QVariant& volumeLabel, const QString& addedAt) {
    QSqlQuery q(db());
    if (!run(q, QStringLiteral(
                 "INSERT INTO folders (path, root_path, label, recursive, removable, "
                 "volume_label, added_at) VALUES (?, ?, ?, ?, ?, ?, ?)"),
             {path, rootPath, label, recursive ? 1 : 0, removable ? 1 : 0, volumeLabel, addedAt}))
        return -1;
    return q.lastInsertId().toInt();
}

QVector<FolderRow> PhotoRepository::activeFolders() {
    QVector<FolderRow> out;
    QSqlQuery q(db());
    q.exec(QStringLiteral("SELECT id, path, root_path, recursive, enabled, removable "
                          "FROM folders WHERE enabled = 1 AND deleted_at IS NULL"));
    while (q.next())
        out.push_back({q.value(0).toInt(), q.value(1).toString(), q.value(2).toString(),
                       q.value(3).toBool(), q.value(4).toBool(), q.value(5).toBool()});
    return out;
}

QVector<FolderRow> PhotoRepository::allFolders() {
    QVector<FolderRow> out;
    QSqlQuery q(db());
    q.exec(QStringLiteral("SELECT id, path, root_path, recursive, enabled, removable FROM folders"));
    while (q.next())
        out.push_back({q.value(0).toInt(), q.value(1).toString(), q.value(2).toString(),
                       q.value(3).toBool(), q.value(4).toBool(), q.value(5).toBool()});
    return out;
}

void PhotoRepository::setFolderAutoDisabled(int folderId, bool autoDisabled) {
    // Couper (ou rétablir) la surveillance sans jamais toucher aux données
    // historiques. enabled suit auto_disabled pour arrêter les passes.
    QSqlQuery q(db());
    run(q, QStringLiteral("UPDATE folders SET auto_disabled = ?, enabled = ? WHERE id = ?"),
        {autoDisabled ? 1 : 0, autoDisabled ? 0 : 1, folderId});
}

void PhotoRepository::setFolderScanned(int folderId, const QString& when) {
    QSqlQuery q(db());
    run(q, QStringLiteral("UPDATE folders SET last_scan_at = ? WHERE id = ?"), {when, folderId});
}

bool PhotoRepository::getFolder(int folderId, FolderRow* out) {
    QSqlQuery q(db());
    run(q, QStringLiteral("SELECT id, path, root_path, recursive, enabled, removable "
                          "FROM folders WHERE id = ?"), {folderId});
    if (!q.next())
        return false;
    if (out)
        *out = {q.value(0).toInt(), q.value(1).toString(), q.value(2).toString(),
                q.value(3).toBool(), q.value(4).toBool(), q.value(5).toBool()};
    return true;
}

QJsonArray PhotoRepository::listFoldersDetail() {
    QJsonArray arr;
    QSqlQuery q(db());
    q.exec(QStringLiteral(
        "SELECT id, path, root_path, label, enabled, auto_disabled, recursive, "
        "removable, volume_label, analytics_excluded, added_at, last_scan_at, deleted_at "
        "FROM folders ORDER BY path"));
    while (q.next())
        arr.append(rowToJson(q));
    return arr;
}

void PhotoRepository::setFolderEnabled(int folderId, bool enabled) {
    // Action volontaire de l'utilisateur : elle lève le drapeau auto_disabled.
    QSqlQuery q(db());
    run(q, QStringLiteral("UPDATE folders SET enabled = ?, auto_disabled = 0 WHERE id = ?"),
        {enabled ? 1 : 0, folderId});
}

void PhotoRepository::setFolderMedia(int folderId, bool removable, const QVariant& volumeLabel) {
    // Régler le caractère amovible et le libellé de volume. Ne touche jamais aux
    // fichiers : c'est une propriété de la sélection, appliquée dès la prochaine passe.
    QSqlQuery q(db());
    run(q, QStringLiteral("UPDATE folders SET removable = ?, volume_label = ? WHERE id = ?"),
        {removable ? 1 : 0, volumeLabel, folderId});
}

void PhotoRepository::setFolderAnalyticsExcluded(int folderId, bool excluded) {
    // Bascule NON destructive : les données restent, seules les analyses les ignorent.
    QSqlQuery q(db());
    run(q, QStringLiteral("UPDATE folders SET analytics_excluded = ? WHERE id = ?"),
        {excluded ? 1 : 0, folderId});
}

void PhotoRepository::softDeleteFolder(int folderId, const QString& now) {
    // Retrait DOUX : les fichiers passent 'deleted' (conservés), la sélection est
    // désactivée et horodatée. La donnée n'est jamais supprimée physiquement ;
    // `deleted_at` la classe comme retirée (fenêtre séparée dans PhotoHub).
    QSqlQuery q1(db());
    run(q1, QStringLiteral("UPDATE files SET state = 'deleted', disappeared_at = ? "
                           "WHERE folder_id = ? AND state != 'deleted'"), {now, folderId});
    QSqlQuery q2(db());
    run(q2, QStringLiteral("UPDATE folders SET enabled = 0, deleted_at = ? WHERE id = ?"),
        {now, folderId});
}

void PhotoRepository::restoreFolder(int folderId) {
    // Annule un retrait doux : la sélection redevient surveillée et active. Les
    // fichiers restent 'deleted' jusqu'à la prochaine passe, qui les ravive
    // (touchSeen/updateFile repassent 'present'). auto_disabled est remis à plat :
    // c'est un choix volontaire de l'utilisateur, comme setFolderEnabled.
    QSqlQuery q(db());
    run(q, QStringLiteral("UPDATE folders SET enabled = 1, auto_disabled = 0, "
                          "deleted_at = NULL WHERE id = ?"), {folderId});
}

int PhotoRepository::folderIdByPath(const QString& path, bool* deleted) {
    QSqlQuery q(db());
    run(q, QStringLiteral("SELECT id, deleted_at FROM folders WHERE path = ?"), {path});
    if (!q.next())
        return -1;
    if (deleted)
        *deleted = !q.value(1).isNull();
    return q.value(0).toInt();
}

// --- Fichiers ---------------------------------------------------------------

KnownFiles PhotoRepository::existingFilesInFolder(int folderId) {
    KnownFiles map;
    QSqlQuery q(db());
    run(q, QStringLiteral("SELECT id, path, size, mtime, state FROM files WHERE folder_id = ?"),
        {folderId});
    while (q.next())
        map.insert(q.value(1).toString(),
                   {q.value(0).toInt(), q.value(2).toLongLong(),
                    q.value(3).toLongLong(), q.value(4).toString()});
    return map;
}

void PhotoRepository::insertFile(int folderId, const FileInfo& info, const ExifData& exif,
                                 bool exifOk, const QString& now) {
    QSqlQuery q(db());
    run(q, QStringLiteral(
             "INSERT INTO files (folder_id, path, directory, filename, extension, file_type, "
             "size, mtime, state, exif_ok, first_seen_at, last_seen_at, last_indexed_at, "
             "taken_at, make, camera_model, lens, focal_length, focal_length_35mm, aperture, "
             "shutter_speed, shutter_speed_s, iso, exposure_compensation, rating, latitude, "
             "longitude, raw_exif) VALUES "
             "(?,?,?,?,?,?,?,?,'present',?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"),
        {folderId, info.path, info.directory, info.filename, info.extension, info.fileType,
         info.size, info.mtime, exifOk ? 1 : 0, now, now, now,
         exif.takenAt, exif.make, exif.cameraModel, exif.lens, exif.focalLength,
         exif.focalLength35mm, exif.aperture, exif.shutterSpeed, exif.shutterSpeedS,
         exif.iso, exif.exposureCompensation, exif.rating, exif.latitude, exif.longitude,
         rawExifVariant(exif)});
}

void PhotoRepository::updateFile(int fileId, const FileInfo& info, const ExifData& exif,
                                 bool exifOk, const QString& now) {
    // Ravive un fichier qui était 'missing'. Si l'extraction a échoué, mettre à
    // jour size/mtime mais NE PAS toucher aux colonnes EXIF : préférer garder
    // l'ancienne valeur plutôt que de l'effacer sur une erreur transitoire.
    QString sql = QStringLiteral(
        "UPDATE files SET directory = ?, filename = ?, extension = ?, file_type = ?, "
        "size = ?, mtime = ?, exif_ok = ?, last_seen_at = ?, last_indexed_at = ?, "
        "state = 'present', disappeared_at = NULL");
    QVariantList binds = {info.directory, info.filename, info.extension, info.fileType,
                          info.size, info.mtime, exifOk ? 1 : 0, now, now};
    if (exifOk) {
        sql += QStringLiteral(
            ", taken_at = ?, make = ?, camera_model = ?, lens = ?, focal_length = ?, "
            "focal_length_35mm = ?, aperture = ?, shutter_speed = ?, shutter_speed_s = ?, "
            "iso = ?, exposure_compensation = ?, rating = ?, latitude = ?, longitude = ?, "
            "raw_exif = ?");
        binds += QVariantList{exif.takenAt, exif.make, exif.cameraModel, exif.lens,
                              exif.focalLength, exif.focalLength35mm, exif.aperture,
                              exif.shutterSpeed, exif.shutterSpeedS, exif.iso,
                              exif.exposureCompensation, exif.rating, exif.latitude,
                              exif.longitude, rawExifVariant(exif)};
    }
    sql += QStringLiteral(" WHERE id = ?");
    binds += fileId;
    QSqlQuery q(db());
    run(q, sql, binds);
}

void PhotoRepository::touchSeen(int fileId, const QString& now) {
    // Fichier inchangé : noter qu'il est toujours là. Ravive un 'missing' réapparu.
    QSqlQuery q(db());
    run(q, QStringLiteral("UPDATE files SET last_seen_at = ?, state = 'present', "
                          "disappeared_at = NULL WHERE id = ?"), {now, fileId});
}

void PhotoRepository::markMissing(const QVector<int>& fileIds, const QString& now) {
    if (fileIds.isEmpty())
        return;
    QStringList holders;
    QVariantList binds = {now};
    for (int id : fileIds) { holders << QStringLiteral("?"); binds << id; }
    QSqlQuery q(db());
    run(q, QStringLiteral("UPDATE files SET state = 'missing', disappeared_at = ? "
                          "WHERE id IN (%1) AND state != 'missing'").arg(holders.join(',')),
        binds);
}

// --- Méta du catalogue -------------------------------------------------------

int PhotoRepository::readLevel() {
    QSqlQuery q(db());
    if (!q.exec(QStringLiteral("SELECT value FROM meta WHERE key = 'read_level'")) || !q.next())
        return 1;
    return qMax(1, q.value(0).toString().toInt());
}

void PhotoRepository::setReadLevel(int level) {
    QSqlQuery q(db());
    run(q, QStringLiteral("INSERT INTO meta (key, value) VALUES ('read_level', ?) "
                          "ON CONFLICT(key) DO UPDATE SET value = excluded.value"),
        {QString::number(level)});
}

int PhotoRepository::presentFiles() {
    QSqlQuery q(db());
    return (q.exec(QStringLiteral("SELECT COUNT(*) FROM files WHERE state='present'")) && q.next())
               ? q.value(0).toInt() : 0;
}

// --- Passes -----------------------------------------------------------------

int PhotoRepository::startRun(const QString& mode, const QString& trigger,
                              const QString& startedAt) {
    QSqlQuery q(db());
    if (!run(q, QStringLiteral(
                 "INSERT INTO index_runs (started_at, mode, trigger, state) "
                 "VALUES (?, ?, ?, 'running')"), {startedAt, mode, trigger}))
        return -1;
    return q.lastInsertId().toInt();
}

void PhotoRepository::finishRun(int runId, const QString& state, const RunCounts& counts,
                                const QString& finishedAt) {
    QSqlQuery q(db());
    run(q, QStringLiteral(
             "UPDATE index_runs SET finished_at = ?, state = ?, files_seen = ?, files_new = ?, "
             "files_updated = ?, files_missing = ?, files_unavailable = ?, errors_count = ? "
             "WHERE id = ?"),
        {finishedAt, state, counts.seen, counts.created, counts.updated, counts.missing,
         counts.unavailable, counts.errors, runId});
}

void PhotoRepository::logError(int runId, const QVariant& path, const QString& stage,
                               const QString& message, const QString& when) {
    QSqlQuery q(db());
    run(q, QStringLiteral(
             "INSERT INTO index_errors (run_id, path, stage, message, occurred_at) "
             "VALUES (?, ?, ?, ?, ?)"), {runId, path, stage, message, when});
}

// --- Lectures ---------------------------------------------------------------

QJsonObject PhotoRepository::statusCounts() {
    // /status est servi par le thread HTTP UNIQUE et sonde par morfMonitor (timeout
    // 3 s). summary() (DISTINCT, EXISTS correles) dure plus de 10 s sur une grosse base
    // pendant une indexation : /status devenait muet et l'activite en cours restait
    // invisible. Ici, uniquement les trois compteurs que /status expose.
    auto scalar = [this](const QString& sql) -> int {
        QSqlQuery q(db());
        q.exec(sql);
        return q.next() ? q.value(0).toInt() : 0;
    };
    QJsonObject o;
    o["files_present"]  = scalar(QStringLiteral("SELECT COUNT(*) FROM files WHERE state='present'"));
    o["files_missing"]  = scalar(QStringLiteral("SELECT COUNT(*) FROM files WHERE state='missing'"));
    o["folders_active"] = scalar(QStringLiteral("SELECT COUNT(*) FROM folders WHERE enabled=1"));
    return o;
}

QJsonObject PhotoRepository::summary() {
    auto scalar = [this](const QString& sql) -> int {
        QSqlQuery q(db());
        q.exec(sql);
        return q.next() ? q.value(0).toInt() : 0;
    };
    QJsonArray yearsArr = years();
    QJsonObject o;
    o["files_total"]    = scalar(QStringLiteral("SELECT COUNT(*) FROM files"));
    o["files_present"]  = scalar(QStringLiteral("SELECT COUNT(*) FROM files WHERE state='present'"));
    o["files_missing"]  = scalar(QStringLiteral("SELECT COUNT(*) FROM files WHERE state='missing'"));
    o["folders_total"]  = scalar(QStringLiteral("SELECT COUNT(*) FROM folders"));
    o["folders_active"] = scalar(QStringLiteral("SELECT COUNT(*) FROM folders WHERE enabled=1"));
    // Boîtiers / objectifs / années : dimensions ANALYTIQUES, elles respectent
    // l'exclusion d'analyse (un dossier sorti des analyses n'y compte plus). Les
    // totaux bruts de photothèque ci-dessus (total/présentes/disparues, dossiers)
    // décrivent au contraire TOUTE la base indexée : ils l'ignorent volontairement.
    o["cameras"]        = scalar(QStringLiteral("SELECT COUNT(DISTINCT camera_model) FROM files "
                                                "WHERE ") + analyzablePredicate() +
                                                QStringLiteral(" AND camera_model IS NOT NULL"));
    o["lenses"]         = scalar(QStringLiteral("SELECT COUNT(DISTINCT lens) FROM files "
                                                "WHERE ") + analyzablePredicate() +
                                                QStringLiteral(" AND lens IS NOT NULL"));
    o["years"]          = yearsArr;

    // Couverture du CONTEXTE (morfphoto-context/2), par RÉPERTOIRE de photos présentes.
    // Trois états distincts : qualified (ligne ok), invalid (ligne invalide), unqualified
    // (aucun `.morfphoto.json` valide). unqualified n'est jamais fusionné avec INCONNU,
    // qui est une valeur de `context` (donc comptée parmi les qualifiés).
    const int dirsTotal = scalar(QStringLiteral(
        "SELECT COUNT(*) FROM (SELECT DISTINCT directory FROM files WHERE state='present')"));
    const int qualified = scalar(QStringLiteral(
        "SELECT COUNT(*) FROM folder_contexts c WHERE c.status='ok' AND EXISTS "
        "(SELECT 1 FROM files f WHERE f.directory=c.directory AND f.state='present')"));
    const int invalid = scalar(QStringLiteral(
        "SELECT COUNT(*) FROM folder_contexts c WHERE c.status='invalid' AND EXISTS "
        "(SELECT 1 FROM files f WHERE f.directory=c.directory AND f.state='present')"));
    auto coverageBy = [this](const QString& column) -> QJsonObject {
        QJsonObject by;
        QSqlQuery q(db());
        q.exec(QStringLiteral(
            "SELECT c.%1 AS v, COUNT(*) AS n FROM folder_contexts c "
            "WHERE c.status='ok' AND c.%1 IS NOT NULL AND EXISTS "
            "(SELECT 1 FROM files f WHERE f.directory=c.directory AND f.state='present') "
            "GROUP BY c.%1 ORDER BY n DESC, v").arg(column));
        while (q.next())
            by.insert(q.value(0).toString(), q.value(1).toInt());
        return by;
    };
    QJsonObject contexts;
    contexts["qualified"]   = qualified;
    contexts["invalid"]     = invalid;
    contexts["unqualified"] = dirsTotal - qualified - invalid;
    contexts["by_context"]  = coverageBy(QStringLiteral("context"));
    contexts["by_subject"]  = coverageBy(QStringLiteral("subject"));
    o["contexts"] = contexts;
    return o;
}

QJsonObject PhotoRepository::listPhotos(const QVariantMap& filters, int page, int pageSize) {
    QStringList clauses;
    QVariantList binds;
    for (auto it = filters.constBegin(); it != filters.constEnd(); ++it) {
        const QString col = filterColumn(it.key());
        if (col.isEmpty() || it.value().isNull())
            continue;
        clauses << (col + QStringLiteral(" = ?"));
        binds << it.value();
    }
    const QString where = clauses.isEmpty() ? QString()
                                            : QStringLiteral(" WHERE ") + clauses.join(QStringLiteral(" AND "));

    int total = 0;
    {
        QSqlQuery q(db());
        run(q, QStringLiteral("SELECT COUNT(*) FROM files") + where, binds);
        if (q.next())
            total = q.value(0).toInt();
    }

    // Borner page et taille avant le produit : (page - 1) * pageSize en int deborde
    // (comportement indefini) pour une page enorme venue de la requete. Calcul en 64 bits.
    constexpr int kMaxPage = 1000000;
    page = qBound(1, page, kMaxPage);
    pageSize = qMax(1, pageSize);
    const qint64 offset = static_cast<qint64>(page - 1) * pageSize;
    QVariantList pageBinds = binds;
    pageBinds << pageSize << offset;
    QSqlQuery q(db());
    // Exclut raw_exif (lourd) ; la fiche complète le donne via getPhoto.
    run(q, QStringLiteral(
             "SELECT id, folder_id, path, directory, filename, extension, file_type, size, mtime, "
             "taken_at, taken_year, make, camera_model, lens, focal_length, focal_length_35mm, "
             "aperture, shutter_speed, shutter_speed_s, iso, exposure_compensation, rating, "
             "latitude, longitude, state FROM files") + where +
             QStringLiteral(" ORDER BY taken_at IS NULL, taken_at, id LIMIT ? OFFSET ?"),
        pageBinds);

    QJsonArray items;
    while (q.next())
        items.append(rowToJson(q));

    QJsonObject o;
    o["items"]     = items;
    o["total"]     = total;
    o["page"]      = page;
    o["page_size"] = pageSize;
    return o;
}

QStringList PhotoRepository::directorySample(const QString& directory, int count) {
    if (count < 1)
        count = 1;
    QSqlQuery q(db());
    // Ordre par prise de vue puis NOM : un RAW et son JPEG (meme prise, meme instant)
    // tombent cote a cote, ce qui rend la deduplication par radical fiable.
    run(q, QStringLiteral(
             "SELECT path, filename FROM files "
             "WHERE directory = ? AND state = 'present' "
             "ORDER BY taken_at IS NULL, taken_at, filename, id"),
        {directory});

    // Une entree par PRISE : on deduplique par radical (nom sans extension), pour ne
    // pas compter deux fois le RAW et le JPEG d'une meme photo.
    QStringList paths;
    QSet<QString> seenStems;
    while (q.next()) {
        const QString path     = q.value(0).toString();
        const QString filename = q.value(1).toString();
        const int dot  = filename.lastIndexOf(QLatin1Char('.'));
        const QString stem = (dot > 0 ? filename.left(dot) : filename).toLower();
        if (seenStems.contains(stem))
            continue;
        seenStems.insert(stem);
        paths << path;
    }

    // Echantillon REPARTI sur tout le dossier, pas les N premieres : deux photos qui
    // se suivent sont souvent la meme scene (rafale, ou RAW+JPEG deja ecarte). On prend
    // des prises espacees, centrees dans leur tranche, pour un apercu representatif de
    // la journee entiere.
    const int n = paths.size();
    if (n <= count)
        return paths;
    QStringList out;
    out.reserve(count);
    for (int i = 0; i < count; ++i) {
        qint64 idx = (static_cast<qint64>(i) * n) / count + (n / count) / 2;
        if (idx >= n)
            idx = n - 1;
        out << paths.at(static_cast<int>(idx));
    }
    return out;
}

QJsonObject PhotoRepository::getPhoto(int fileId, bool* found) {
    QSqlQuery q(db());
    run(q, QStringLiteral("SELECT * FROM files WHERE id = ?"), {fileId});
    if (!q.next()) {
        if (found) *found = false;
        return {};
    }
    if (found) *found = true;
    return rowToJson(q);
}

QJsonArray PhotoRepository::distinct(const QString& column, const QString& label) {
    // `column` vient d'un appelant interne fixe, jamais d'une entrée client.
    QJsonArray arr;
    QSqlQuery q(db());
    q.exec(QStringLiteral("SELECT %1 AS %2, COUNT(*) AS count FROM files "
                          "WHERE %3 AND %1 IS NOT NULL "
                          "GROUP BY %1 ORDER BY count DESC, %2")
               .arg(column, label, analyzablePredicate()));
    while (q.next())
        arr.append(rowToJson(q));
    return arr;
}

QJsonArray PhotoRepository::distinctCameras() { return distinct(QStringLiteral("camera_model"), QStringLiteral("camera")); }
QJsonArray PhotoRepository::distinctLenses()  { return distinct(QStringLiteral("lens"), QStringLiteral("lens")); }
QJsonArray PhotoRepository::distinctFocals()  { return distinct(QStringLiteral("focal_length"), QStringLiteral("focal_length")); }

QJsonArray PhotoRepository::years() {
    QJsonArray arr;
    QSqlQuery q(db());
    q.exec(QStringLiteral("SELECT taken_year AS year, COUNT(*) AS count FROM files "
                          "WHERE ") + analyzablePredicate() +
                          QStringLiteral(" AND taken_year IS NOT NULL "
                          "GROUP BY taken_year ORDER BY taken_year"));
    while (q.next())
        arr.append(rowToJson(q));
    return arr;
}

namespace {

// Clé de comparaison d'un objectif : casse et espaces ne distinguent pas deux objectifs, et « 24.0 »
// vaut « 24 » (partie décimale nulle). Même règle que Sillage.
QString lensKey(const QString& lens) {
    const QString f = lens.toLower();
    QString out;
    for (int i = 0; i < f.size(); ++i) {
        const QChar c = f[i];
        if (c.isSpace()) continue;
        if (c == QLatin1Char('.') && i > 0 && f[i - 1].isDigit()) {
            int j = i + 1;
            while (j < f.size() && f[j] == QLatin1Char('0')) ++j;
            if (j > i + 1 && (j == f.size() || !f[j].isDigit())) { i = j - 1; continue; }
        }
        out += c;
    }
    return out;
}

// Un téléphone a plusieurs caméras (« Pixel 7 Pro back camera 6.81mm f/1.85 ») : un seul équipement,
// nommé d'après le téléphone.
QString lensGroupName(const QString& lens) {
    static const QRegularExpression phone(
        QStringLiteral("^\\s*(.+?)\\s+(?:back|rear|front)\\s+camera\\b"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = phone.match(lens);
    return m.hasMatch() ? m.captured(1).trimmed() : lens;
}

// « ---- » : Sony l'écrit quand aucun objectif ne parle au boîtier. Ce n'est pas un objectif.
bool isNoLens(const QString& lens) {
    const QString t = lens.trimmed();
    return !t.isEmpty() && t.indexOf(QRegularExpression(QStringLiteral("[^-]"))) < 0;
}

// Un numéro de série exploitable : « 0 » ou « 00000000 » sont des valeurs par défaut de certains boîtiers.
bool usableSerial(const QString& s) {
    return s.size() >= 5 && s.indexOf(QRegularExpression(QStringLiteral("[^0 -]"))) >= 0;
}

// Nom de marque lisible (« NIKON CORPORATION » -> « Nikon »), comme Sillage. Marque inconnue : mots de société retirés.
QString makeName(const QString& make) {
    QString name = make.trimmed();
    if (name.isEmpty()) return name;
    const QString low = name.toLower();
    static const QVector<QPair<const char*, const char*>> known = {
        {"konica minolta", "Konica Minolta"}, {"om digital", "OM System"}, {"om system", "OM System"},
        {"fuji", "Fujifilm"}, {"nikon", "Nikon"}, {"canon", "Canon"}, {"sony", "Sony"}, {"olympus", "Olympus"},
        {"pentax", "Pentax"}, {"ricoh", "Ricoh"}, {"panasonic", "Panasonic"}, {"leica", "Leica"},
        {"samsung", "Samsung"}, {"sigma", "Sigma"}, {"kodak", "Kodak"}, {"minolta", "Minolta"},
        {"casio", "Casio"}, {"hasselblad", "Hasselblad"}, {"apple", "Apple"}, {"google", "Google"},
        {"dji", "DJI"}, {"gopro", "GoPro"}};
    for (const auto& k : known)
        if (low.startsWith(QLatin1String(k.first))) return QString::fromLatin1(k.second);
    static const QRegularExpression company(
        QStringLiteral("[ ,]+(corporation|corp\\.?|company|co\\.?|ltd\\.?|inc\\.?|imaging)$"),
        QRegularExpression::CaseInsensitiveOption);
    QString cut;
    while (cut != name) { cut = name; name.remove(company); name = name.trimmed(); }
    return name;
}

// Le modèle sans la marque en tête (« NIKON D700 » -> « D700 ») : même boîtier que « D700 ».
QString cameraModelName(const QString& model) {
    static const QStringList makes = {"nikon", "canon", "sony", "olympus", "fujifilm", "pentax", "panasonic", "leica",
                                      "samsung", "ricoh", "kodak", "minolta", "konica", "sigma", "casio", "hasselblad"};
    const QString name = model.trimmed();
    const int space = name.indexOf(QLatin1Char(' '));
    if (space < 0) return name;
    if (makes.contains(name.left(space).toLower())) {
        const QString rest = name.mid(space).trimmed();
        if (!rest.isEmpty()) return rest;
    }
    return name;
}

// Mode d'exposition (nombre EXIF, indépendant de la langue) -> clé neutre. 0 = « non défini » : rien n'est dit.
QString exposureModeKey(int code) {
    switch (code) {
    case 1: return QStringLiteral("manual");
    case 2: return QStringLiteral("program");
    case 3: return QStringLiteral("aperture_priority");
    case 4: return QStringLiteral("shutter_priority");
    case 5: return QStringLiteral("creative");
    case 6: return QStringLiteral("action");
    case 7: return QStringLiteral("portrait");
    case 8: return QStringLiteral("landscape");
    default: return QString();
    }
}

// Premier style d'image que ExifTool a su nommer. « Unknown (47385) » est l'absence de nom, pas un style.
QString pictureStyle(const QJsonObject& o) {
    static const char* const keys[] = {"FilmMode", "PictureControlName", "CreativeStyle", "PhotoStyle",
                                       "PictureMode", "ImageTone", "PictureStyle"};
    for (const char* k : keys) {
        const QString v = o.value(QLatin1String(k)).toString().trimmed();
        if (!v.isEmpty() && !v.startsWith(QLatin1String("Unknown ("))) return v;
    }
    return QString();
}

} // namespace

// Marque de chaque modèle : celle que portent le plus de photos de ce modèle, donnée à toutes ses photos
// (y compris les exports qui l'ont perdue). Clé = nom du modèle sans marque.
QHash<QString, QString> PhotoRepository::makeOfModel() {
    QHash<QString, QHash<QString, int>> votes;
    QSqlQuery mq(db());
    if (mq.exec(QStringLiteral("SELECT camera_model, make, COUNT(*) FROM files WHERE ") + analyzablePredicate() +
                QStringLiteral(" AND camera_model IS NOT NULL AND make IS NOT NULL AND TRIM(make) <> '' GROUP BY 1, 2"))) {
        while (mq.next()) {
            const QString brand = makeName(mq.value(1).toString());
            if (!brand.isEmpty()) votes[cameraModelName(mq.value(0).toString())][brand] += mq.value(2).toInt();
        }
    }
    QHash<QString, QString> out;
    for (auto m = votes.constBegin(); m != votes.constEnd(); ++m) {
        QString best; int bestN = -1;
        for (auto b = m.value().constBegin(); b != m.value().constEnd(); ++b)
            if (b.value() > bestN || (b.value() == bestN && b.key() < best)) { best = b.key(); bestN = b.value(); }
        out.insert(m.key(), best);
    }
    return out;
}

// Un objectif écrit de plusieurs façons est un seul objectif ; le nom affiché est celui que ExifTool
// donne aussi comme LensID (son nom complet), sinon l'écriture la plus fréquente. Deux noms qui partagent un
// numéro de série d'objectif sont un même objectif. Rien n'est modifié dans le catalogue.
// Clé = lensKey(lensGroupName(texte brut)) ; valeur = nom affiché.
QHash<QString, QString> PhotoRepository::lensShownNames() {
    struct Row { QString text, serial, id; int n; };
    QVector<Row> rows;
    QSqlQuery lq(db());
    // json_extract : lecture du JSON brut gardé avec chaque photo (niveau de lecture 2 pour les numéros de série).
    if (!lq.exec(QStringLiteral(
            "SELECT lens, CASE WHEN json_valid(raw_exif) THEN CAST(json_extract(raw_exif, '$.LensSerialNumber') AS TEXT) END, "
            "CASE WHEN json_valid(raw_exif) THEN CAST(json_extract(raw_exif, '$.LensID') AS TEXT) END, COUNT(*) "
            "FROM files f WHERE ") + analyzablePredicate() +
            QStringLiteral(" AND lens IS NOT NULL AND TRIM(lens) <> '' GROUP BY 1, 2, 3"))) {
        qWarning() << "morfPhoto: regroupement des objectifs impossible" << lq.lastError().text();
        return {};
    }
    while (lq.next())
        rows.push_back({lensGroupName(lq.value(0).toString()), lq.value(1).toString().trimmed(),
                        lensGroupName(lq.value(2).toString().trimmed()), lq.value(3).toInt()});

    QHash<QString, QString> parent;   // union-find sur les clés d'objectif
    auto root = [&parent](QString k) { while (parent.value(k, k) != k) k = parent.value(k); return k; };
    QHash<QString, QString> bySerial;
    for (const Row& r : rows) {
        const QString key = lensKey(r.text);
        parent.insert(key, parent.value(key, key));
        if (!r.id.isEmpty() && !isNoLens(r.text)) {
            const QString idKey = lensKey(r.id);
            parent.insert(idKey, parent.value(idKey, idKey));
            if (root(idKey) != root(key)) parent[root(key)] = root(idKey);
        }
        if (!usableSerial(r.serial)) continue;
        const auto seen = bySerial.constFind(r.serial);
        if (seen == bySerial.constEnd()) bySerial.insert(r.serial, key);
        else if (root(key) != root(seen.value())) parent[root(key)] = root(seen.value());
    }
    QHash<QString, QHash<QString, int>> spellings;   // groupe -> écriture -> photos
    QHash<QString, QSet<QString>> idKeys;
    for (const Row& r : rows) {
        spellings[root(lensKey(r.text))][r.text] += r.n;
        if (!r.id.isEmpty()) idKeys[root(lensKey(r.text))].insert(lensKey(r.id));
    }
    QHash<QString, QString> shownOf;
    for (auto g = spellings.constBegin(); g != spellings.constEnd(); ++g) {
        QString best; int bestN = -1; bool bestId = false;
        for (auto w = g.value().constBegin(); w != g.value().constEnd(); ++w) {
            const bool isId = idKeys.value(g.key()).contains(lensKey(w.key()));
            const bool better = best.isNull() || (isId != bestId ? isId
                : (w.value() > bestN || (w.value() == bestN && w.key() < best)));
            if (better) { best = w.key(); bestN = w.value(); bestId = isId; }
        }
        shownOf.insert(g.key(), best.trimmed());
    }
    QHash<QString, QString> out;
    for (auto it = parent.constBegin(); it != parent.constEnd(); ++it)
        out.insert(it.key(), shownOf.value(root(it.key())));
    return out;
}

QJsonObject PhotoRepository::photoDataset(bool withLibrary, bool withGps) {
    // Dictionnaires : chaque chaine repetee (boitier, objectif, type) n'est stockee
    // qu'une fois ; les colonnes ne portent que son index. Un QHash retient l'index
    // deja attribue, un QJsonArray garde l'ordre d'apparition (l'index EST la position).
    QJsonArray camDict, lensDict, typeDict, ctxDict, subjDict;
    QHash<QString, int> camIdx, lensIdx, typeIdx, ctxIdx, subjIdx;
    QJsonArray modeDict, styleDict;
    QHash<QString, int> modeIdx, styleIdx;
    QJsonArray expMode, picStyle;   // façon de prendre la photo (balises ExifTool, niveau de lecture 2)
    auto intern = [](const QVariant& v, QJsonArray& dict, QHash<QString, int>& idx) -> QJsonValue {
        if (v.isNull())
            return QJsonValue::Null;   // valeur absente preservee (jamais un index bidon)
        const QString s = v.toString();
        auto it = idx.constFind(s);
        if (it != idx.constEnd())
            return it.value();
        const int n = dict.size();
        dict.append(s);
        idx.insert(s, n);
        return n;
    };
    // Un reel brut, ou null si la colonne est NULL (pas de 0 trompeur).
    auto num = [](const QVariant& v) -> QJsonValue {
        return v.isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue::fromVariant(v);
    };

    QJsonArray takenAt, camera, lens, fileType, focal, focal35, aperture, iso, shutterS, folder;
    QJsonArray context, subject;   // contexte photographique (morfphoto-context/2)
    QJsonArray fingerprint;   // empreinte de dedup (une par photo), pour l'analyse multi-sources
    int count = 0;

    // Colonnes de la bibliotheque (contrat morfphoto-library/1, §9) : une ligne par photo,
    // jamais par version, pour que les copies ne gonflent pas les comptages. La version
    // principale est celle qui porte le plus petit numero. Les valeurs inconnues restent null.
    QJsonArray libPicked;
    QJsonArray libRating, libRejected, libEdited, libEditedAny, libRatingMax, libVersions,
               libLabels, libSource, libKeywords;
    QJsonArray gpsLat, gpsLon, gpsSrcCol, gpsDict;   // position (with=gps)
    QHash<QString, int> gpsIdx;
    QJsonArray kwDict, srcDict, lblDict;
    QHash<QString, int> kwIdx, srcIdx, lblIdx;
    QHash<int, QStringList> principalKeywords;   // id de fichier -> mots-cles de la version principale
    if (withLibrary) {
        QSqlQuery kq(db());
        kq.exec(QStringLiteral(
            "SELECT v.file_id, k.keyword FROM library_keywords k JOIN library_versions v ON v.id = k.version_id "
            "WHERE v.version = (SELECT MIN(version) FROM library_versions WHERE file_id = v.file_id) "
            "ORDER BY k.keyword"));
        while (kq.next())
            principalKeywords[kq.value(0).toInt()] << kq.value(1).toString();
    }

    const QHash<QString, QString> lensShown = lensShownNames();
    const QHash<QString, QString> makeOf = makeOfModel();
    QSqlQuery q(db());
    // Un seul parcours des photos presentes ; ordre chronologique stable et utile.
    // filename et size ne sont PAS exposes : ils servent uniquement a calculer
    // l'empreinte (le dataset reste anonyme, seule l'empreinte opaque en sort).
    // Jointure GAUCHE sur folder_contexts (cle = repertoire) : context/subject sont deux
    // dimensions INDEPENDANTES, null si le dossier n'est pas qualifie. La distinction
    // null (aucun .morfphoto.json) vs "INCONNU" (valeur choisie) est ainsi preservee.
    QString sql = QStringLiteral(
        "SELECT f.taken_at, f.camera_model, f.lens, f.file_type, f.focal_length, "
        "f.focal_length_35mm, f.aperture, f.iso, f.shutter_speed_s, f.folder_id, "
        "f.filename, f.size, c.context, c.subject, f.id");
    if (withLibrary)
        sql += QStringLiteral(
            ", lf.versions, lf.main_source, pv.rating, pv.rejected, pv.edited, pv.labels, "
            "CASE WHEN pv.sources LIKE '%\"color_labels\"%' THEN 1 ELSE 0 END, "
            "CASE WHEN pv.sources LIKE '%\"keywords\"%' THEN 1 ELSE 0 END, "
            "(SELECT MAX(edited) FROM library_versions WHERE file_id = f.id), "
            "(SELECT MAX(rating) FROM library_versions WHERE file_id = f.id), pv.picked");
    // Position : l'EXIF du fichier fait autorite, le sidecar ne sert qu'a defaut (contrat library, §3).
    // Les colonnes viennent APRES celles de la bibliotheque : leurs rangs ne bougent pas.
    const int gpsBase = withLibrary ? 26 : 15;
    if (withGps)
        sql += QStringLiteral(
            ", COALESCE(f.latitude, lf.gps_latitude), COALESCE(f.longitude, lf.gps_longitude), "
            "CASE WHEN f.latitude IS NOT NULL AND f.longitude IS NOT NULL THEN 'file' ELSE lf.gps_source END");
    // Balises brutes (style de prise de vue) : EN DERNIER, après la position, pour ne pas décaler les rangs.
    const int rawIdx = gpsBase + (withGps ? 3 : 0);
    sql += QStringLiteral(", f.raw_exif");
    sql += QStringLiteral(" FROM files f LEFT JOIN folder_contexts c ON c.directory = f.directory");
    if (withLibrary || withGps)
        sql += QStringLiteral(" LEFT JOIN library_files lf ON lf.file_id = f.id");
    if (withLibrary)
        sql += QStringLiteral(
            " LEFT JOIN library_versions pv ON pv.file_id = f.id AND pv.version = "
            "(SELECT MIN(version) FROM library_versions WHERE file_id = f.id)");
    sql += QStringLiteral(" WHERE ") + analyzablePredicate()
         + QStringLiteral(" ORDER BY f.taken_at IS NULL, f.taken_at, f.id");
    q.exec(sql);
    while (q.next()) {
        takenAt.append(num(q.value(0)));
        {
            // Boîtier : marque devant le modèle (« Nikon Z6 »), sauf si le modèle la porte déjà.
            QVariant cv = q.value(1);
            if (!cv.isNull()) {
                const QString model = cameraModelName(cv.toString());
                const QString brand = makeOf.value(model);
                cv = (brand.isEmpty() || model.startsWith(brand, Qt::CaseInsensitive))
                         ? model : brand + QLatin1Char(' ') + model;
            }
            camera.append(intern(cv, camDict, camIdx));
        }
        {
            const QJsonObject raw = QJsonDocument::fromJson(q.value(rawIdx).toString().toUtf8()).object();
            const QString mode = exposureModeKey(qRound(raw.value(QLatin1String("ExposureProgram")).toDouble()));
            expMode.append(intern(mode.isEmpty() ? QVariant() : QVariant(mode), modeDict, modeIdx));
            const QString style = pictureStyle(raw);
            picStyle.append(intern(style.isEmpty() ? QVariant() : QVariant(style), styleDict, styleIdx));
        }
        {
            QVariant lv = q.value(2);
            if (!lv.isNull()) {
                const QString raw = lv.toString();
                if (isNoLens(raw)) lv = QVariant();   // « ---- » : aucun objectif déclaré
                else {
                    const auto shown = lensShown.constFind(lensKey(lensGroupName(raw)));
                    if (shown != lensShown.constEnd()) lv = shown.value();
                }
            }
            lens.append(intern(lv, lensDict, lensIdx));
        }
        fileType.append(intern(q.value(3), typeDict, typeIdx));
        focal.append(num(q.value(4)));
        focal35.append(num(q.value(5)));
        aperture.append(num(q.value(6)));
        iso.append(num(q.value(7)));
        shutterS.append(num(q.value(8)));
        folder.append(num(q.value(9)));
        fingerprint.append(fingerprintOf(q.value(10).toString(), q.value(11).toLongLong(),
                                         q.value(0).toString()));
        context.append(intern(q.value(12), ctxDict, ctxIdx));
        subject.append(intern(q.value(13), subjDict, subjIdx));
        if (withLibrary) {
            const bool known = !q.value(15).isNull();   // une ligne library_files existe
            libVersions.append(known ? QJsonValue(q.value(15).toInt()) : QJsonValue(QJsonValue::Null));
            libSource.append(intern(q.value(16), srcDict, srcIdx));
            libRating.append(num(q.value(17)));
            libRejected.append(q.value(18).isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue(q.value(18).toInt() != 0));
            libEdited.append(q.value(19).isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue(q.value(19).toInt() != 0));
            libEditedAny.append(q.value(23).isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue(q.value(23).toInt() != 0));
            libRatingMax.append(num(q.value(24)));
            libPicked.append(q.value(25).isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue(q.value(25).toInt() != 0));
            // Etiquettes et mots-cles : connus seulement si le sidecar principal les porte
            // (liste vide connue ≠ inconnu).
            if (q.value(21).toInt() != 0) {
                QJsonArray idx;
                for (const QString& n : labelNames(q.value(20).toInt()))
                    idx.append(intern(n, lblDict, lblIdx));
                libLabels.append(idx);
            } else {
                libLabels.append(QJsonValue(QJsonValue::Null));
            }
            if (q.value(22).toInt() != 0) {
                QJsonArray idx;
                for (const QString& k : principalKeywords.value(q.value(14).toInt()))
                    idx.append(intern(k, kwDict, kwIdx));
                libKeywords.append(idx);
            } else {
                libKeywords.append(QJsonValue(QJsonValue::Null));
            }
        }
        if (withGps) {
            // null reste null : une photo sans position n'est pas a (0, 0).
            gpsLat.append(num(q.value(gpsBase)));
            gpsLon.append(num(q.value(gpsBase + 1)));
            gpsSrcCol.append(intern(q.value(gpsBase + 2), gpsDict, gpsIdx));
        }
        ++count;
    }

    QJsonObject columns{
        {"taken_at", takenAt}, {"camera", camera}, {"lens", lens}, {"file_type", fileType},
        {"focal_length", focal}, {"focal_length_35mm", focal35}, {"aperture", aperture},
        {"iso", iso}, {"shutter_speed_s", shutterS}, {"folder_id", folder},
        {"context", context}, {"subject", subject},
        {"fingerprint", fingerprint},
        {"exposure_mode", expMode}, {"picture_style", picStyle},
    };
    if (withLibrary) {
        columns.insert(QStringLiteral("rating"), libRating);
        columns.insert(QStringLiteral("rejected"), libRejected);
        columns.insert(QStringLiteral("edited"), libEdited);
        columns.insert(QStringLiteral("edited_any"), libEditedAny);
        columns.insert(QStringLiteral("picked"), libPicked);
        columns.insert(QStringLiteral("rating_max"), libRatingMax);
        columns.insert(QStringLiteral("versions"), libVersions);
        columns.insert(QStringLiteral("color_labels"), libLabels);
        columns.insert(QStringLiteral("source"), libSource);
        columns.insert(QStringLiteral("keywords"), libKeywords);
    }
    if (withGps) {
        columns.insert(QStringLiteral("latitude"), gpsLat);
        columns.insert(QStringLiteral("longitude"), gpsLon);
        columns.insert(QStringLiteral("gps_source"), gpsSrcCol);
    }
    QJsonObject dictionaries{
        {"camera", camDict}, {"lens", lensDict}, {"file_type", typeDict},
        {"context", ctxDict}, {"subject", subjDict},
        {"exposure_mode", modeDict}, {"picture_style", styleDict},
    };
    if (withGps)
        dictionaries.insert(QStringLiteral("gps_source"), gpsDict);
    if (withLibrary) {
        dictionaries.insert(QStringLiteral("keyword"), kwDict);
        dictionaries.insert(QStringLiteral("source"), srcDict);
        dictionaries.insert(QStringLiteral("color_label"), lblDict);
    }

    // Libellés des dossiers : la colonne folder_id porte l'identifiant brut ; cette
    // table de correspondance id -> libellé permet à la couche d'analyse de filtrer
    // et d'étiqueter par dossier sans deviner un nom. Libellé = label si présent,
    // sinon le chemin. Clé en texte (JSON n'a pas de clé entière).
    QJsonObject folders;
    {
        QSqlQuery fq(db());
        fq.exec(QStringLiteral("SELECT id, COALESCE(label, path) FROM folders"));
        while (fq.next())
            folders.insert(QString::number(fq.value(0).toInt()), fq.value(1).toString());
    }

    return QJsonObject{
        {"count", count}, {"dictionaries", dictionaries}, {"columns", columns},
        {"folders", folders},
    };
}

// --- Contexte photographique par répertoire (morfphoto-context/2) -----------
//
// La table folder_contexts est une PROJECTION reconstructible des `.morfphoto.json`.
// Le fichier disque reste souverain ; la base n'est qu'un cache d'index.

void PhotoRepository::upsertContext(const FolderContext& ctx) {
    // UPSERT par répertoire (clé unique) : une passe met à jour sans dupliquer.
    const QString warnings = ctx.warnings.isEmpty()
        ? QString() : ctx.warnings.join(QLatin1Char(','));
    QSqlQuery q(db());
    run(q, QStringLiteral(
             "INSERT INTO folder_contexts "
             "(directory, schema, context, subject, motif, description, created, updated, "
             " source_mtime, status, warnings, error, indexed_at) "
             "VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?) "
             "ON CONFLICT(directory) DO UPDATE SET "
             " schema=excluded.schema, context=excluded.context, subject=excluded.subject, "
             " motif=excluded.motif, description=excluded.description, created=excluded.created, "
             " updated=excluded.updated, source_mtime=excluded.source_mtime, "
             " status=excluded.status, warnings=excluded.warnings, error=excluded.error, "
             " indexed_at=excluded.indexed_at"),
        {ctx.directory, ctx.schema, ctx.context, ctx.subject, ctx.motif, ctx.description,
         ctx.created, ctx.updated, ctx.sourceMtime, ctx.status,
         warnings.isEmpty() ? QVariant() : QVariant(warnings), ctx.error,
         QDateTime::currentDateTimeUtc().toString(Qt::ISODate)});
}

void PhotoRepository::deleteContextRow(const QString& directory) {
    QSqlQuery q(db());
    run(q, QStringLiteral("DELETE FROM folder_contexts WHERE directory = ?"), {directory});
}

QHash<QString, qint64> PhotoRepository::knownContextMtimes() {
    QHash<QString, qint64> out;
    QSqlQuery q(db());
    q.exec(QStringLiteral("SELECT directory, source_mtime FROM folder_contexts"));
    while (q.next())
        out.insert(q.value(0).toString(), q.value(1).toLongLong());
    return out;
}

bool PhotoRepository::directoryHasPhotos(const QString& directory) {
    QSqlQuery q(db());
    run(q, QStringLiteral("SELECT 1 FROM files WHERE directory = ? AND state = 'present' LIMIT 1"),
        {directory});
    return q.next();
}

QJsonObject PhotoRepository::getContext(const QString& directory) {
    QJsonObject o;
    o["directory"]   = directory;
    o["photo_count"] = 0;
    {
        QSqlQuery c(db());
        run(c, QStringLiteral("SELECT COUNT(*) FROM files WHERE directory = ? AND state='present'"),
            {directory});
        if (c.next())
            o["photo_count"] = c.value(0).toInt();
    }
    QSqlQuery q(db());
    run(q, QStringLiteral(
             "SELECT schema, context, subject, motif, description, created, updated, "
             "status, warnings, error FROM folder_contexts WHERE directory = ?"),
        {directory});
    if (!q.next()) {
        // Aucune ligne = aucun `.morfphoto.json` valide : NON QUALIFIÉ (distinct d'INCONNU).
        o["status"] = QStringLiteral("unqualified");
        return o;
    }
    // "invalid" en base reste "invalid" côté API ; sinon "qualified".
    const QString st = q.value(7).toString();
    o["status"]      = (st == QLatin1String("invalid")) ? QStringLiteral("invalid")
                                                        : QStringLiteral("qualified");
    auto sv = [](const QVariant& v) -> QJsonValue {
        return v.isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue(v.toString());
    };
    o["schema"]      = q.value(0).isNull() ? QJsonValue(QJsonValue::Null)
                                           : QJsonValue(q.value(0).toInt());
    o["context"]     = sv(q.value(1));
    o["subject"]     = sv(q.value(2));
    o["motif"]       = sv(q.value(3));
    o["description"] = sv(q.value(4));
    o["created"]     = sv(q.value(5));
    o["updated"]     = sv(q.value(6));
    const QString warnings = q.value(8).toString();
    QJsonArray warr;
    if (!warnings.isEmpty())
        for (const QString& w : warnings.split(QLatin1Char(','), Qt::SkipEmptyParts))
            warr.append(w);
    o["warnings"]    = warr;
    o["error"]       = sv(q.value(9));
    return o;
}

QJsonArray PhotoRepository::listContexts(const QString& statusFilter) {
    QJsonArray arr;
    QSqlQuery q(db());
    // Un répertoire par groupe (files.directory) contenant des photos PRÉSENTES, joint
    // à son contexte éventuel. date = plus ancienne prise de vue du dossier (repli sur
    // le nom du dossier plus bas). L'exclusion analytique n'entre PAS en jeu ici : la
    // qualification concerne toute la photothèque indexée.
    q.exec(QStringLiteral(
        "SELECT f.directory AS directory, COUNT(*) AS photo_count, MIN(f.taken_at) AS date, "
        "c.status, c.context, c.subject, c.motif, c.description, c.updated, c.warnings "
        "FROM files f LEFT JOIN folder_contexts c ON c.directory = f.directory "
        "WHERE f.state = 'present' "
        "GROUP BY f.directory ORDER BY date IS NULL, date, f.directory"));
    while (q.next()) {
        const QString directory = q.value(0).toString();
        const QVariant rawStatus = q.value(3);
        // Statut EXPOSÉ : aucune ligne -> unqualified ; ligne invalide -> invalid ; sinon qualified.
        QString status;
        if (rawStatus.isNull())
            status = QStringLiteral("unqualified");
        else if (rawStatus.toString() == QLatin1String("invalid"))
            status = QStringLiteral("invalid");
        else
            status = QStringLiteral("qualified");
        if (!statusFilter.isEmpty() && statusFilter != status)
            continue;

        auto sv = [](const QVariant& v) -> QJsonValue {
            return v.isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue(v.toString());
        };
        QJsonObject o;
        o["directory"]   = directory;
        o["label"]       = QFileInfo(directory).fileName();
        o["photo_count"] = q.value(1).toInt();
        const QVariant date = q.value(2);
        // date lisible AAAA-MM-JJ si connue, sinon nom du dossier (souvent daté).
        o["date"] = date.isNull() ? QJsonValue(QFileInfo(directory).fileName())
                                   : QJsonValue(date.toString().left(10));
        o["status"]      = status;
        o["context"]     = sv(q.value(4));
        o["subject"]     = sv(q.value(5));
        o["motif"]       = sv(q.value(6));
        o["description"] = sv(q.value(7));
        o["updated"]     = sv(q.value(8));
        const QString warnings = q.value(9).toString();
        QJsonArray warr;
        if (!warnings.isEmpty())
            for (const QString& w : warnings.split(QLatin1Char(','), Qt::SkipEmptyParts))
                warr.append(w);
        o["warnings"]    = warr;
        arr.append(o);
    }
    return arr;
}

QJsonObject PhotoRepository::latestRun(bool* found) {
    QSqlQuery q(db());
    q.exec(QStringLiteral("SELECT * FROM index_runs ORDER BY id DESC LIMIT 1"));
    if (!q.next()) {
        if (found) *found = false;
        return {};
    }
    if (found) *found = true;
    return rowToJson(q);
}

// --- Purge (suppression DÉFINITIVE) -----------------------------------------
//
// Contrairement au retrait doux (state='deleted', réversible), la purge efface
// vraiment les lignes : aucune restauration. Réservée à un choix explicite de
// l'utilisateur (nettoyer un boîtier de test, une année en double, un CD ré-gravé).

// L'effacement d'un dossier (ou de tous les retires) est celui du moteur (SillageIndex) ; ici
// seulement le nombre de photos concernees, a compter AVANT.
int PhotoRepository::countFolderFiles(int folderId) {
    QSqlQuery q(db());
    run(q, QStringLiteral("SELECT COUNT(*) FROM files WHERE folder_id IN (SELECT id FROM folders "
                          "WHERE id = ? OR (? = 0 AND deleted_at IS NOT NULL))"), {folderId, folderId});
    return q.next() ? q.value(0).toInt() : 0;
}

QJsonObject PhotoRepository::listUnreadable(int limit) {
    const QString where = QStringLiteral(" FROM files WHERE state = 'present' AND exif_ok = 0");
    QSqlQuery c(db());
    c.exec(QStringLiteral("SELECT COUNT(*)") + where);
    const int total = c.next() ? c.value(0).toInt() : 0;
    QSqlQuery q(db());
    run(q, QStringLiteral("SELECT path") + where + QStringLiteral(" ORDER BY path LIMIT ?"), {limit});
    QJsonArray items;
    while (q.next())
        items.append(rowToJson(q));
    return {{QStringLiteral("total"), total}, {QStringLiteral("truncated"), total > items.size()},
            {QStringLiteral("items"), items}};
}

int PhotoRepository::purgeByYear(int year) {
    // taken_year est une colonne calculée (année de prise de vue). Toutes les
    // sélections confondues : c'est une suppression par critère, pas par dossier.
    QSqlQuery q(db());
    run(q, QStringLiteral("DELETE FROM files WHERE taken_year = ?"), {year});
    const int n = q.numRowsAffected();
    return n < 0 ? 0 : n;
}

int PhotoRepository::purgeByCamera(const QString& camera) {
    QSqlQuery q(db());
    run(q, QStringLiteral("DELETE FROM files WHERE camera_model = ?"), {camera});
    const int n = q.numRowsAffected();
    return n < 0 ? 0 : n;
}

int PhotoRepository::purgeAll() {
    // Remise à zéro complète du domaine : fichiers, sélections et historique des
    // passes. L'ordre respecte les clés étrangères (enfants d'abord). La base et son
    // schéma restent en place (aucune migration à rejouer), seulement vidés.
    QSqlQuery qc(db());
    run(qc, QStringLiteral("SELECT COUNT(*) FROM files"));
    const int n = qc.next() ? qc.value(0).toInt() : 0;
    QSqlQuery q1(db()); run(q1, QStringLiteral("DELETE FROM index_errors"));
    QSqlQuery q2(db()); run(q2, QStringLiteral("DELETE FROM files"));
    QSqlQuery q3(db()); run(q3, QStringLiteral("DELETE FROM index_runs"));
    QSqlQuery q4(db()); run(q4, QStringLiteral("DELETE FROM folders"));
    return n;
}

} // namespace morfphoto
