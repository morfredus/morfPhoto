#include "morfphoto/SillageIndex.h"

#include <mutex>
#include <vector>

#include "sillage/catalog.h"
#include "sillage/engine.h"
#include "sillage/scanner.h"

namespace morfphoto {

QString runSillagePass(const SillagePassParams& p,
                       const std::function<void(const sillage::IndexProgress&)>& progress,
                       const std::function<bool()>& cancelled) {
    std::string error;
    // ReadWrite : le moteur applique lui-meme ses migrations de schema (la base reste lisible par
    // le depot Qt, qui accepte un schema plus recent que le sien tant qu'il n'y touche pas).
    auto db = sillage::Database::open(p.dbPath.toStdString(), sillage::Database::Mode::ReadWrite, &error);
    if (!db || !db->migrate(&error))
        return QStringLiteral("moteur Sillage : ") + QString::fromStdString(error);

    sillage::Catalog catalog(*db);
    sillage::IndexOptions opt;
    for (const QString& r : p.roots)
        opt.roots.push_back(sillage::normalizedPath(r.toStdString()));
    for (const QString& s : p.providers)
        opt.providers.push_back(s.toStdString());
    opt.exif.binary    = p.exiftoolBinary.toStdString();
    opt.exif.stayOpen  = p.stayOpen;
    opt.probeTimeoutMs = p.probeTimeoutMs;
    opt.full           = p.full;
    opt.trigger        = p.trigger.toStdString();
    opt.progress       = progress;
    opt.cancelled      = cancelled;

    std::vector<int> ids(p.folderIds.begin(), p.folderIds.end());
    const sillage::IndexResult r = sillage::runIndex(catalog, opt, ids);
    // "interrupted" n'est pas une erreur : une source partie ou un arret demande laissent la base saine.
    if (!r.error.empty())
        return QString::fromStdString(r.error);
    if (r.state == "failed" || r.state == "incomplete")
        return QStringLiteral("passe %1 (%2 ecritures en echec)").arg(QString::fromStdString(r.state)).arg(r.writeFailures);
    return {};
}

QString eraseSillageFolders(const QString& dbPath, int folderId) {
    std::string error;
    auto db = sillage::Database::open(dbPath.toStdString(), sillage::Database::Mode::ReadWrite, &error);
    if (!db || !db->migrate(&error))
        return QStringLiteral("moteur Sillage : ") + QString::fromStdString(error);
    sillage::Catalog catalog(*db);
    const bool ok = folderId ? catalog.deleteFolder(folderId) : catalog.purgeRemovedFolders();
    return ok ? QString() : QString::fromStdString(catalog.error());
}

struct AnalysisEngine::Impl {
    std::mutex mutex;            // une requete a la fois : charger remplace le jeu de photos
    sillage::Engine engine;
    QString loadedRevision;
};

AnalysisEngine::AnalysisEngine() : d(new Impl) {}
AnalysisEngine::~AnalysisEngine() = default;

QByteArray AnalysisEngine::call(const QByteArray& request, const QString& dbPath, const QString& revision, bool library) {
    std::lock_guard<std::mutex> lock(d->mutex);
    if (d->loadedRevision != revision) {
        std::string error;
        auto db = sillage::Database::open(dbPath.toStdString(), sillage::Database::Mode::ReadOnly, &error);
        if (!db)
            return QByteArray("{\"ok\":false,\"error\":{\"code\":\"no_dataset\",\"message\":\"base illisible\"}}");
        sillage::LoadOptions opt;
        opt.library = library;
        sillage::LoadResult r = sillage::loadDataset(*db, opt);
        if (!r.dataset)
            return QByteArray("{\"ok\":false,\"error\":{\"code\":\"no_dataset\",\"message\":\"jeu de photos non charge\"}}");
        d->engine.load(r.dataset);
        d->loadedRevision = revision;
    }
    const std::string out = d->engine.call(std::string_view(request.constData(), static_cast<size_t>(request.size())));
    return QByteArray::fromStdString(out);
}

} // namespace morfphoto
