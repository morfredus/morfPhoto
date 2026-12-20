// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
//
// The context file a photographer leaves in a folder: what kind of outing it was (context) and what it
// shows (subject). The file stays the truth; the catalog only keeps a rebuildable copy. Same contract and
// same rules as morfPhoto (`morfphoto-context/2`), so both programs read a file the same way.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sillage {

inline const char* const kContextFileName = ".morfphoto.json";

struct FolderContext {
    std::string directory;  // the folder the photos are in (set by the caller)
    int schema = 0;
    std::optional<std::string> context, subject, motif, description, created, updated;
    std::int64_t sourceMtime = 0;        // date of the file read (set by the caller): nothing is read twice
    std::string status;                  // "ok" or "invalid"
    std::vector<std::string> warnings;   // future_schema, context_unknown, subject_unknown, subject_missing
    std::string error;                   // why it is invalid
};

// The seven contexts and six subjects of the contract. A value outside them is kept as written (upper case)
// and reported as a warning, never converted.
const std::vector<std::string>& knownContexts();
const std::vector<std::string>& knownSubjects();

// Reads a context file. `schema` and `context` are required, `subject` too from schema 2; a missing one makes
// the file invalid. A newer `schema` is read as well as possible (warning). Text is trimmed and an empty
// optional text is "none".
FolderContext parseContext(std::string_view bytes);

}  // namespace sillage
