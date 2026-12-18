#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AdblockHandle AdblockHandle;

typedef struct BrowseBaiBlockDecision {
    bool blocked;
    char* redirect_data_uri;
} BrowseBaiBlockDecision;

typedef struct BrowseBaiCosmeticResult {
    char* hide_css;
    char* injected_script;
    bool generichide;
} BrowseBaiCosmeticResult;

AdblockHandle* browsebai_adblock_create(const char* filter_list_utf8);
void browsebai_adblock_destroy(AdblockHandle* handle);

BrowseBaiBlockDecision browsebai_adblock_check(
    const AdblockHandle* handle,
    const char* url_utf8,
    const char* source_url_utf8,
    const char* request_type_utf8);

BrowseBaiCosmeticResult browsebai_adblock_cosmetic(
    const AdblockHandle* handle,
    const char* url_utf8);

void browsebai_adblock_free_string(char* ptr);

#ifdef __cplusplus
}
#endif
