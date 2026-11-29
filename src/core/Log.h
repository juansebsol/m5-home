// Home Deck — structured serial logging.
//
// Every line is "[CATEGORY] message". Secrets (local keys, Wi-Fi passwords,
// decrypted payloads containing credentials) must never be passed to these
// macros. Debug-level output compiles out when HD_LOG_VERBOSE is 0.
#pragma once

#include <cstdio>

#ifndef HD_LOG_VERBOSE
#define HD_LOG_VERBOSE 0
#endif

#define HD_LOG(cat, fmt, ...) printf("[" cat "] " fmt "\n", ##__VA_ARGS__)

#if HD_LOG_VERBOSE
#define HD_LOGD(cat, fmt, ...) printf("[" cat "] " fmt "\n", ##__VA_ARGS__)
#else
#define HD_LOGD(cat, fmt, ...) \
    do {                       \
    } while (0)
#endif

#define HD_LOGE(fmt, ...) printf("[ERROR] " fmt "\n", ##__VA_ARGS__)
