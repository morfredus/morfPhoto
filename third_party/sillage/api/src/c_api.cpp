// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>

#define SILLAGE_C_BUILD
#include "sillage.h"
#include "sillage/engine.h"

struct sillage_engine {
    sillage::Engine engine;
};

namespace {
char* copyOut(const std::string& s) {
    char* p = static_cast<char*>(std::malloc(s.size() + 1));
    if (p != nullptr) std::memcpy(p, s.c_str(), s.size() + 1);
    return p;
}
}  // namespace

extern "C" {

int sillage_abi_version(void) { return 1; }

sillage_engine* sillage_create(const char*) { return new (std::nothrow) sillage_engine; }

char* sillage_call(sillage_engine* e, const char* request) {
    if (e == nullptr || request == nullptr) {
        return copyOut(R"({"v":1,"id":null,"ok":false,"error":{"code":"bad_request","message":"null engine or request"}})");
    }
    try {
        return copyOut(e->engine.call(request));
    } catch (...) {  // call() does not throw; this keeps the promise even if memory runs out inside it
        return nullptr;
    }
}

void sillage_free_string(char* text) { std::free(text); }

void sillage_destroy(sillage_engine* e) { delete e; }

}  // extern "C"
