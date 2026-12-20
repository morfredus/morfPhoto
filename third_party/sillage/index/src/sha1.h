// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#pragma once

#include <string>

namespace sillage::detail {

// SHA-1 of the bytes, as 40 lowercase hexadecimal digits. Not a security measure: it is the digest morfPhoto
// stores to tell whether a photo's sidecars changed, and the two programs must write the same one.
std::string sha1Hex(const std::string& bytes);

}  // namespace sillage::detail
