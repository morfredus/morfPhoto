/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial */
/* C interface of the engine: opaque handle, UTF-8 strings, no C++ type, no exception.
 * One entry point (sillage_call) carries every operation, so adding an operation never changes
 * this file. Only the JSON contract (docs/en/API.md) evolves, under its own version number. */
#ifndef SILLAGE_H
#define SILLAGE_H

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#  ifdef SILLAGE_C_BUILD
#    define SILLAGE_API __declspec(dllexport)
#  else
#    define SILLAGE_API __declspec(dllimport)
#  endif
#else
#  define SILLAGE_API __attribute__((visibility("default")))
#endif

typedef struct sillage_engine sillage_engine;

/* Version of this C interface (changes only if this file breaks). */
SILLAGE_API int sillage_abi_version(void);

/* options_json is reserved: pass NULL or "{}". Returns NULL if memory ran out. */
SILLAGE_API sillage_engine* sillage_create(const char* options_json);

/* Runs one JSON request and returns the JSON response, never NULL except when memory ran out.
 * Release the string with sillage_free_string. */
SILLAGE_API char* sillage_call(sillage_engine* engine, const char* request_json);

SILLAGE_API void sillage_free_string(char* text);
SILLAGE_API void sillage_destroy(sillage_engine* engine);

#ifdef __cplusplus
}
#endif

#endif /* SILLAGE_H */
