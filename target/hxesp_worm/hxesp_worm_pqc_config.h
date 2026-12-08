#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// The configuration of mlkem-native and mldsa-native, the ML-KEM-768 and
// ML-DSA-65 of esp-pqc's liboqs. Only encapsulation and verification are
// called. Their temporaries are on the heap while they run instead of on lwIP's
// stack. Both use esp-pqc's standalone Keccak. The four way Keccak would keep
// four states on the stack.

#include <stdlib.h>

#define MLK_CONFIG_PARAMETER_SET 768
#define MLK_CONFIG_NAMESPACE_PREFIX hxesp_worm_kem
#define MLK_CONFIG_FIPS202_CUSTOM_HEADER "esp_mlk_fips202_glue.h"
#define MLK_CONFIG_SERIAL_FIPS202_ONLY

// The caller provides the randomness.
#define MLK_CONFIG_NO_RANDOMIZED_API

#define MLK_CONFIG_CUSTOM_ALLOC_FREE
#define MLK_CUSTOM_ALLOC(v, T, N) T* v = (T*)malloc(sizeof(T) * (N))
#define MLK_CUSTOM_FREE(v, T, N) free(v)

#define MLD_CONFIG_PARAMETER_SET 65
#define MLD_CONFIG_NAMESPACE_PREFIX hxesp_worm_dsa
#define MLD_CONFIG_FIPS202_CUSTOM_HEADER "esp_mld_fips202_glue.h"
#define MLD_CONFIG_SERIAL_FIPS202_ONLY
#define MLD_CONFIG_NO_KEYPAIR_API
#define MLD_CONFIG_NO_SIGN_API

// The matrix is expanded a row at a time.
#define MLD_CONFIG_REDUCE_RAM

#define MLD_CONFIG_CUSTOM_ALLOC_FREE
#define MLD_CUSTOM_ALLOC(v, T, N) T* v = (T*)malloc(sizeof(T) * (N))
#define MLD_CUSTOM_FREE(v, T, N) free(v)
