# Moteur Sillage embarque (copie vendoree dans third_party/sillage, voir scripts/sync-sillage.*).
# On n'ajoute que le moteur, sans l'application ni les tests ni l'executable CLI : les cibles
# sont EXCLUDE_FROM_ALL, seules celles que morfPhoto lie reellement sont compilees.
set(SILLAGE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sillage")
file(STRINGS "${SILLAGE_DIR}/VERSION" SILLAGE_VERSION_LINE LIMIT_COUNT 1)
set(SILLAGE_BUILD "embedded")
# Qt charge deja le SQLite du systeme dans ce processus : une seule copie, sinon les verrous POSIX
# de la base partagee s'annulent d'une copie a l'autre a la fermeture d'une connexion.
set(SILLAGE_SYSTEM_SQLITE ON CACHE BOOL "" FORCE)
set(_sillage_save_pic ${CMAKE_POSITION_INDEPENDENT_CODE})
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
foreach(_d third_party core providers/json-dataset providers/sidecars providers/exiftool
           providers/sqlite providers/fs providers/context index api)
    add_subdirectory("${SILLAGE_DIR}/${_d}" "sillage/${_d}" EXCLUDE_FROM_ALL)
endforeach()
set(CMAKE_POSITION_INDEPENDENT_CODE ${_sillage_save_pic})
