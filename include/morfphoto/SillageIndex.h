// Passe d'indexation confiee au moteur Sillage (bibliotheque embarquee, meme processus).
// Le moteur ecrit dans la meme base que morfPhoto ; morfPhoto garde la boucle, la progression
// et l'arret : cette fonction ne fait que traduire ses reglages en options du moteur.
#pragma once

#include <functional>
#include <memory>
#include <QByteArray>
#include <QString>
#include <QStringList>

#include "sillage/indexer.h"

namespace morfphoto {

struct SillagePassParams {
    QString     dbPath;
    QStringList roots;
    QStringList providers;          // fournisseurs de bibliotheque, par priorite
    QString     exiftoolBinary;
    bool        stayOpen = true;
    int         probeTimeoutMs = 5000;
    bool        full = false;
    QString     trigger;
    QVector<int> folderIds;         // vide = tous les dossiers actifs
};

// Lance une passe ; renvoie le message d'erreur (vide si la passe s'est terminee proprement
// ou a ete interrompue a la demande). `cancelled` est interroge entre deux fichiers.
QString runSillagePass(const SillagePassParams& p,
                       const std::function<void(const sillage::IndexProgress&)>& progress,
                       const std::function<bool()>& cancelled);

// Analyses (comptages, matrices, profil, qualite...) servies par le moteur sur le contenu de la base.
// Le jeu de photos est charge a la premiere requete, puis recharge quand la revision du catalogue change.
class AnalysisEngine {
public:
    AnalysisEngine();
    ~AnalysisEngine();
    // `request` : une requete JSON du contrat Sillage (voir docs de Sillage, API.md) ; renvoie sa reponse JSON.
    QByteArray call(const QByteArray& request, const QString& dbPath, const QString& revision, bool library);
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace morfphoto
