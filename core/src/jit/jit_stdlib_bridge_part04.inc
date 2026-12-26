    if (!resultFloat) {
        int64_t s = (scalarType == 2 ? (scalarBits != 0 ? 1 : 0) : static_cast<int64_t>(scalarBits));
        if (arr->elemType == JIT_ARRAY_PACKED_INT && s >= INT32_MIN && s <= INT32_MAX) {
            nevaarize::vecMulAdd_i32_to_i64(reinterpret_cast<const int32_t*>(arr->data), s, 0,
                                            resArr->data, static_cast<size_t>(n));
            return resData;
        }
        for (int64_t i = 0; i < n; ++i) resArr->data[i] = jit_array_load_value(arr, i) * s;
        return resData;
    }

    double scalar = 0.0;
    if (scalarFloat) {
        std::memcpy(&scalar, &scalarBits, sizeof(double));
    } else {
        scalar = static_cast<double>(scalarType == 2 ? (scalarBits != 0 ? 1 : 0) : static_cast<int64_t>(scalarBits));
    }
    if (arr->elemType == 1) {
        nevaarize::vecScalarMul_f64(reinterpret_cast<double*>(resArr->data),
                                    reinterpret_cast<const double*>(arr->data), scalar, static_cast<size_t>(n));
        return resData;
    }
    double* out = reinterpret_cast<double*>(resArr->data);
    for (int64_t i = 0; i < n; ++i) out[i] = jit_array_num_at(arr, i) * scalar;
    return resData;
}

static double jit_numeric_scalar_double(uint64_t bits, int64_t type) {
    if (type == 1) {
        double d = 0.0;
        std::memcpy(&d, &bits, sizeof(d));
        return d;
    }
    if (type == 2) return bits != 0 ? 1.0 : 0.0;
    return static_cast<double>(static_cast<int64_t>(bits));
}

static int64_t jit_numeric_scalar_int(uint64_t bits, int64_t type) {
    if (type == 2) return bits != 0 ? 1 : 0;
    return static_cast<int64_t>(bits);
}

static void* jit_simd_affine(void* arrPtr, uint64_t mulBits, int64_t mulType,
                             uint64_t addBits, int64_t addType) {
    JITExecutionGuard guard;
    JITArray* arr = jit_simd_array_arg(arrPtr);
    if (!arr) return nullptr;
    if (mulType != 0 && mulType != 1 && mulType != 2) {
        jit_raise_runtime_error("Numeric array operation requires an integer or float multiplier");
    }
    if (addType != 0 && addType != 1 && addType != 2) {
        jit_raise_runtime_error("Numeric array operation requires an integer or float offset");
    }
    int64_t n = arr->size;
    bool resultFloat = mulType == 1 || addType == 1 || arr->elemType == 1 ||
                       (arr->elemType == 255 && jit_array_range_has_float(arr, n));
    if (!resultFloat) {
        int64_t mul = jit_numeric_scalar_int(mulBits, mulType);
        int64_t add = jit_numeric_scalar_int(addBits, addType);
        if (arr->elemType == JIT_ARRAY_PACKED_INT && n > 0 &&
            mul >= INT32_MIN && mul <= INT32_MAX) {
            void* packedData = jit_alloc_typed_array(n, JIT_ARRAY_PACKED_INT);
            if (!packedData) return nullptr;
            JITArray* packedArr = jit_simd_array_arg(packedData);
            if (nevaarize::vecMulAdd_i32_to_i32_checked(
                    reinterpret_cast<const int32_t*>(arr->data), mul, add,
                    reinterpret_cast<int32_t*>(packedArr->data), static_cast<size_t>(n))) {
                return packedData;
            }
        }
        void* resData = jit_alloc_typed_array(n, 0);
        if (!resData) return nullptr;
        JITArray* resArr = jit_simd_array_arg(resData);
        if (n == 0) return resData;
        if (arr->elemType == JIT_ARRAY_PACKED_INT && mul >= INT32_MIN && mul <= INT32_MAX) {
            nevaarize::vecMulAdd_i32_to_i64(reinterpret_cast<const int32_t*>(arr->data), mul, add,
                                            resArr->data, static_cast<size_t>(n));
            return resData;
        }
        for (int64_t i = 0; i < n; ++i) {
            resArr->data[i] = static_cast<int64_t>(jit_array_num_at(arr, i)) * mul + add;
        }
        return resData;
    }
    double mul = jit_numeric_scalar_double(mulBits, mulType);
    double add = jit_numeric_scalar_double(addBits, addType);
    void* resData = jit_alloc_typed_array(n, 1);
    if (!resData) return nullptr;
    JITArray* resArr = jit_simd_array_arg(resData);
    for (int64_t i = 0; i < n; ++i) {
        resArr->data[i] = jit_double_bits(jit_array_num_at(arr, i) * mul + add);
    }
    return resData;
}

extern "C" void* jit_simd_mul_add(void* arrayPtr, int64_t mulValue, int64_t mulType,
                                  int64_t addValue, int64_t addType) {
    return jit_simd_affine(arrayPtr, static_cast<uint64_t>(mulValue), mulType,
                           static_cast<uint64_t>(addValue), addType);
}

extern "C" void* jit_map_reserve(void* entriesPtr, int64_t expected, int64_t expectedType) {
    JITExecutionGuard guard;
    if (!entriesPtr) return nullptr;
    JITMap* map = jit_map_from_entries_checked(entriesPtr);
    if (!map) jit_raise_runtime_error("Map reserve requires a map receiver");
    int64_t count = (expectedType == 1)
        ? static_cast<int64_t>(std::llround(jit_numeric_scalar_double(static_cast<uint64_t>(expected), expectedType)))
        : jit_numeric_scalar_int(static_cast<uint64_t>(expected), expectedType);
    if (count < 0) jit_raise_runtime_error("Map reserve requires a non-negative count");
    if (map->size > (1ll << 40) - count) jit_raise_runtime_error("Map capacity exceeds addressable memory");
    int64_t needed = map->size + count;
    int64_t cap = 1;
    while (cap * 4 < needed * 5) {
        if (cap > (1ll << 40)) jit_raise_runtime_error("Map capacity exceeds addressable memory");
        cap *= 2;
    }
    if (cap <= map->capacity) return entriesPtr;
    JITMap* orig = reinterpret_cast<JITMap*>(static_cast<char*>(entriesPtr) - offsetof(JITMap, entries));
    size_t totalBytes = sizeof(JITMap) + (static_cast<size_t>(cap) - 1) * sizeof(JITMapEntry);
    void* mem = jitGC.allocate(totalBytes); if (!mem) jit_raise_runtime_error("Out of memory while reserving map");
    JITMap* resized = static_cast<JITMap*>(mem);
    resized->magic = JIT_MAP_MAGIC;
    resized->padding = map->padding & JIT_MAP_REF_FLAG;
    resized->capacity = cap;
    resized->size = map->size;
    for (int64_t i = 0; i < map->capacity; ++i) {
        if (map->entries[i].state != 1) continue;
        int64_t key = map->entries[i].key;
        int64_t keyType = map->entries[i].keyType;
        uint64_t hash = map->entries[i].hash;
        if (hash == 0) {
            if (keyType == 4) {
                const JITString* sk = reinterpret_cast<const JITString*>(
                    static_cast<const char*>(reinterpret_cast<const void*>(static_cast<intptr_t>(key))) - offsetof(JITString, data));
                hash = static_cast<uint64_t>(jitHashBytes32(sk->data, static_cast<size_t>(sk->length)));
            } else {
                hash = jitMapHashNonStringKey(key, keyType);
            }
        }
        int64_t idx = static_cast<int64_t>(hash & static_cast<uint64_t>(cap - 1));
        while (resized->entries[idx].state == 1) idx = (idx + 1) & (cap - 1);
        resized->entries[idx] = map->entries[i];
        resized->entries[idx].hash = static_cast<uint32_t>(hash);
    }
    map->size = -1;
    map->entries[0].state = 0;
    map->entries[0].key = reinterpret_cast<int64_t>(resized->entries);
    map->entries[0].value = 0;
    map->entries[0].keyType = 0;
    map->entries[0].valType = 0;
    if (map->capacity > 1) {
        std::memset(&map->entries[1], 0, static_cast<size_t>(map->capacity - 1) * sizeof(JITMapEntry));
    }
    (void)orig;
    return static_cast<void*>(resized->entries);
}

template <int P>
static inline void bitonicSortPacked(int32_t* a) {
    for (int k = 2; k <= P; k <<= 1) {
        for (int j = k >> 1; j > 0; j >>= 1) {
            for (int i = 0; i < P; ++i) {
                int ixj = i ^ j;
                if (ixj <= i) continue;
                bool asc = (i & k) == 0;
                int32_t lo = a[i] < a[ixj] ? a[i] : a[ixj];
                int32_t hi = a[i] < a[ixj] ? a[ixj] : a[i];
                a[i] = asc ? lo : hi;
                a[ixj] = asc ? hi : lo;
            }
        }
    }
}

#if defined(__x86_64__) || defined(_M_X64)
__attribute__((target("avx2")))
static inline __m256i nva_bitonic_within(__m256i v, __m256i partnerIdx,
                                         __m256i lowerMask, __m256i ascMask) {
    __m256i other = _mm256_permutevar8x32_epi32(v, partnerIdx);
    __m256i mn = _mm256_min_epi32(v, other);
    __m256i mx = _mm256_max_epi32(v, other);
    __m256i ascVal = _mm256_blendv_epi8(mx, mn, lowerMask);
    __m256i descVal = _mm256_blendv_epi8(mn, mx, lowerMask);
    return _mm256_blendv_epi8(descVal, ascVal, ascMask);
}

__attribute__((target("avx2")))
static void nva_sort_i32_le32_avx2(int32_t* dst, int64_t n) {
    alignas(32) int32_t tmp[32];
    int64_t i = 0;
    for (; i < n; ++i) tmp[i] = dst[i];
    for (; i < 32; ++i) tmp[i] = INT_MAX;
    __m256i idx1 = _mm256_setr_epi32(1, 0, 3, 2, 5, 4, 7, 6);
    __m256i idx2 = _mm256_setr_epi32(2, 3, 0, 1, 6, 7, 4, 5);
    __m256i idx4 = _mm256_setr_epi32(4, 5, 6, 7, 0, 1, 2, 3);
    __m256i lower1 = _mm256_setr_epi32(-1, 0, -1, 0, -1, 0, -1, 0);
    __m256i lower2 = _mm256_setr_epi32(-1, -1, 0, 0, -1, -1, 0, 0);
    __m256i lower4 = _mm256_setr_epi32(-1, -1, -1, -1, 0, 0, 0, 0);
    __m256i allAsc = _mm256_set1_epi32(-1);
    __m256i allDesc = _mm256_setzero_si256();
    __m256i byBit1 = _mm256_setr_epi32(-1, -1, 0, 0, -1, -1, 0, 0);
    __m256i byBit2 = _mm256_setr_epi32(-1, -1, -1, -1, 0, 0, 0, 0);
    __m256i v0 = _mm256_load_si256(reinterpret_cast<const __m256i*>(tmp));
    __m256i v1 = _mm256_load_si256(reinterpret_cast<const __m256i*>(tmp + 8));
    __m256i v2 = _mm256_load_si256(reinterpret_cast<const __m256i*>(tmp + 16));
    __m256i v3 = _mm256_load_si256(reinterpret_cast<const __m256i*>(tmp + 24));

    v0 = nva_bitonic_within(v0, idx1, lower1, byBit1);
    v1 = nva_bitonic_within(v1, idx1, lower1, byBit1);
    v2 = nva_bitonic_within(v2, idx1, lower1, byBit1);
    v3 = nva_bitonic_within(v3, idx1, lower1, byBit1);

    v0 = nva_bitonic_within(v0, idx2, lower2, byBit2);
    v1 = nva_bitonic_within(v1, idx2, lower2, byBit2);
    v2 = nva_bitonic_within(v2, idx2, lower2, byBit2);
    v3 = nva_bitonic_within(v3, idx2, lower2, byBit2);
    v0 = nva_bitonic_within(v0, idx1, lower1, byBit2);
    v1 = nva_bitonic_within(v1, idx1, lower1, byBit2);
    v2 = nva_bitonic_within(v2, idx1, lower1, byBit2);
    v3 = nva_bitonic_within(v3, idx1, lower1, byBit2);

    v0 = nva_bitonic_within(v0, idx4, lower4, allAsc);
    v1 = nva_bitonic_within(v1, idx4, lower4, allDesc);
    v2 = nva_bitonic_within(v2, idx4, lower4, allAsc);
    v3 = nva_bitonic_within(v3, idx4, lower4, allDesc);
    v0 = nva_bitonic_within(v0, idx2, lower2, allAsc);
    v1 = nva_bitonic_within(v1, idx2, lower2, allDesc);
    v2 = nva_bitonic_within(v2, idx2, lower2, allAsc);
    v3 = nva_bitonic_within(v3, idx2, lower2, allDesc);
    v0 = nva_bitonic_within(v0, idx1, lower1, allAsc);
    v1 = nva_bitonic_within(v1, idx1, lower1, allDesc);
    v2 = nva_bitonic_within(v2, idx1, lower1, allAsc);
    v3 = nva_bitonic_within(v3, idx1, lower1, allDesc);

    {
        __m256i lo = _mm256_min_epi32(v0, v1);
        __m256i hi = _mm256_max_epi32(v0, v1);
        v0 = lo; v1 = hi;
        lo = _mm256_max_epi32(v2, v3);
        hi = _mm256_min_epi32(v2, v3);
        v2 = lo; v3 = hi;
    }
    v0 = nva_bitonic_within(v0, idx4, lower4, allAsc);
    v1 = nva_bitonic_within(v1, idx4, lower4, allAsc);
    v2 = nva_bitonic_within(v2, idx4, lower4, allDesc);
    v3 = nva_bitonic_within(v3, idx4, lower4, allDesc);
    v0 = nva_bitonic_within(v0, idx2, lower2, allAsc);
    v1 = nva_bitonic_within(v1, idx2, lower2, allAsc);
    v2 = nva_bitonic_within(v2, idx2, lower2, allDesc);
    v3 = nva_bitonic_within(v3, idx2, lower2, allDesc);
    v0 = nva_bitonic_within(v0, idx1, lower1, allAsc);
    v1 = nva_bitonic_within(v1, idx1, lower1, allAsc);
    v2 = nva_bitonic_within(v2, idx1, lower1, allDesc);
    v3 = nva_bitonic_within(v3, idx1, lower1, allDesc);

    {
        __m256i lo = _mm256_min_epi32(v0, v2);
        __m256i hi = _mm256_max_epi32(v0, v2);
        v0 = lo; v2 = hi;
        lo = _mm256_min_epi32(v1, v3);
        hi = _mm256_max_epi32(v1, v3);
        v1 = lo; v3 = hi;
    }
    {
        __m256i lo = _mm256_min_epi32(v0, v1);
        __m256i hi = _mm256_max_epi32(v0, v1);
        v0 = lo; v1 = hi;
        lo = _mm256_min_epi32(v2, v3);
        hi = _mm256_max_epi32(v2, v3);
        v2 = lo; v3 = hi;
    }
    v0 = nva_bitonic_within(v0, idx4, lower4, allAsc);
    v1 = nva_bitonic_within(v1, idx4, lower4, allAsc);
    v2 = nva_bitonic_within(v2, idx4, lower4, allAsc);
    v3 = nva_bitonic_within(v3, idx4, lower4, allAsc);
    v0 = nva_bitonic_within(v0, idx2, lower2, allAsc);
    v1 = nva_bitonic_within(v1, idx2, lower2, allAsc);
    v2 = nva_bitonic_within(v2, idx2, lower2, allAsc);
    v3 = nva_bitonic_within(v3, idx2, lower2, allAsc);
    v0 = nva_bitonic_within(v0, idx1, lower1, allAsc);
    v1 = nva_bitonic_within(v1, idx1, lower1, allAsc);
    v2 = nva_bitonic_within(v2, idx1, lower1, allAsc);
    v3 = nva_bitonic_within(v3, idx1, lower1, allAsc);

    _mm256_store_si256(reinterpret_cast<__m256i*>(tmp), v0);
    _mm256_store_si256(reinterpret_cast<__m256i*>(tmp + 8), v1);
    _mm256_store_si256(reinterpret_cast<__m256i*>(tmp + 16), v2);
    _mm256_store_si256(reinterpret_cast<__m256i*>(tmp + 24), v3);
    for (i = 0; i < n; ++i) dst[i] = tmp[i];
    _mm256_zeroupper();
}
#endif

#if defined(__x86_64__) || defined(_M_X64)
template <int K, int J>
__attribute__((target("avx2"), always_inline))
static inline void nva_bitonic_stage64(__m256i (&v)[8]) {
    if constexpr (J >= 8) {
        constexpr int stride = J / 8;
        #pragma clang loop unroll(full)
        for (int g = 0; g < 8; ++g) {
            if ((g & stride) != 0) continue;
            constexpr bool dummy = true;
            (void)dummy;
            int h = g | stride;
            bool asc = ((g * 8) & K) == 0;
            __m256i a = v[g];
            __m256i b = v[h];
            if (asc) {
                v[g] = _mm256_min_epi32(a, b);
                v[h] = _mm256_max_epi32(a, b);
            } else {
                v[g] = _mm256_max_epi32(a, b);
                v[h] = _mm256_min_epi32(a, b);
            }
        }
    } else {
        __m256i idx1 = _mm256_setr_epi32(1, 0, 3, 2, 5, 4, 7, 6);
        __m256i idx2 = _mm256_setr_epi32(2, 3, 0, 1, 6, 7, 4, 5);
        __m256i idx4 = _mm256_setr_epi32(4, 5, 6, 7, 0, 1, 2, 3);
        __m256i lower1 = _mm256_setr_epi32(-1, 0, -1, 0, -1, 0, -1, 0);
        __m256i lower2 = _mm256_setr_epi32(-1, -1, 0, 0, -1, -1, 0, 0);
        __m256i lower4 = _mm256_setr_epi32(-1, -1, -1, -1, 0, 0, 0, 0);
        __m256i allAsc = _mm256_set1_epi32(-1);
        __m256i allDesc = _mm256_setzero_si256();
        __m256i byBit1 = _mm256_setr_epi32(-1, -1, 0, 0, -1, -1, 0, 0);
        __m256i byBit2 = _mm256_setr_epi32(-1, -1, -1, -1, 0, 0, 0, 0);
        #pragma clang loop unroll(full)
        for (int g = 0; g < 8; ++g) {
            __m256i partnerIdx = J == 1 ? idx1 : (J == 2 ? idx2 : idx4);
            __m256i lowerMask = J == 1 ? lower1 : (J == 2 ? lower2 : lower4);
            __m256i ascMask;
            if constexpr (K >= 8) {
                ascMask = (((g * 8) & K) == 0) ? allAsc : allDesc;
            } else if constexpr (K == 4) {
                ascMask = byBit2;
            } else {
                ascMask = byBit1;
            }
            v[g] = nva_bitonic_within(v[g], partnerIdx, lowerMask, ascMask);
        }
    }
}

__attribute__((target("avx2")))
static void nva_sort_i32_le64_avx2(int32_t* dst, int64_t n) {
    alignas(32) int32_t tmp[64];
    int64_t i = 0;
    for (; i < n; ++i) tmp[i] = dst[i];
    for (; i < 64; ++i) tmp[i] = INT_MAX;
    __m256i v[8];
    for (int g = 0; g < 8; ++g) {
        v[g] = _mm256_load_si256(reinterpret_cast<const __m256i*>(tmp + g * 8));
    }
    nva_bitonic_stage64<2, 1>(v);
    nva_bitonic_stage64<4, 2>(v); nva_bitonic_stage64<4, 1>(v);
    nva_bitonic_stage64<8, 4>(v); nva_bitonic_stage64<8, 2>(v); nva_bitonic_stage64<8, 1>(v);
    nva_bitonic_stage64<16, 8>(v); nva_bitonic_stage64<16, 4>(v);
    nva_bitonic_stage64<16, 2>(v); nva_bitonic_stage64<16, 1>(v);
    nva_bitonic_stage64<32, 16>(v); nva_bitonic_stage64<32, 8>(v);
    nva_bitonic_stage64<32, 4>(v); nva_bitonic_stage64<32, 2>(v);
    nva_bitonic_stage64<32, 1>(v);
    nva_bitonic_stage64<64, 32>(v); nva_bitonic_stage64<64, 16>(v);
    nva_bitonic_stage64<64, 8>(v); nva_bitonic_stage64<64, 4>(v);
    nva_bitonic_stage64<64, 2>(v); nva_bitonic_stage64<64, 1>(v);
    for (int g = 0; g < 8; ++g) {
        _mm256_store_si256(reinterpret_cast<__m256i*>(tmp + g * 8), v[g]);
    }
    for (i = 0; i < n; ++i) dst[i] = tmp[i];
    _mm256_zeroupper();
}
#endif

#if defined(__x86_64__) || defined(_M_X64)
template <int NV, int K, int J>
__attribute__((target("avx2"), always_inline))
static inline void nva_bitonic_stage128(__m256i (&v)[NV]) {
    if constexpr (J >= 8) {
        constexpr int stride = J / 8;
        #pragma clang loop unroll(full)
        for (int g = 0; g < NV; ++g) {
            if ((g & stride) != 0) continue;
            int h = g | stride;
            bool asc = ((g * 8) & K) == 0;
            __m256i a = v[g];
            __m256i b = v[h];
            if (asc) {
                v[g] = _mm256_min_epi32(a, b);
                v[h] = _mm256_max_epi32(a, b);
            } else {
                v[g] = _mm256_max_epi32(a, b);
                v[h] = _mm256_min_epi32(a, b);
            }
        }
    } else {
        __m256i idx = J == 1 ? _mm256_setr_epi32(1, 0, 3, 2, 5, 4, 7, 6)
                    : (J == 2 ? _mm256_setr_epi32(2, 3, 0, 1, 6, 7, 4, 5)
                              : _mm256_setr_epi32(4, 5, 6, 7, 0, 1, 2, 3));
        __m256i lower = J == 1 ? _mm256_setr_epi32(-1, 0, -1, 0, -1, 0, -1, 0)
                      : (J == 2 ? _mm256_setr_epi32(-1, -1, 0, 0, -1, -1, 0, 0)
                                : _mm256_setr_epi32(-1, -1, -1, -1, 0, 0, 0, 0));
        __m256i allAsc = _mm256_set1_epi32(-1);
        __m256i allDesc = _mm256_setzero_si256();
        #pragma clang loop unroll(full)
        for (int g = 0; g < NV; ++g) {
            __m256i ascMask;
            if constexpr (K >= 8) {
                ascMask = (((g * 8) & K) == 0) ? allAsc : allDesc;
            } else if constexpr (K == 4) {
                ascMask = _mm256_setr_epi32(-1, -1, -1, -1, 0, 0, 0, 0);
            } else {
                ascMask = _mm256_setr_epi32(-1, -1, 0, 0, -1, -1, 0, 0);
            }
            v[g] = nva_bitonic_within(v[g], idx, lower, ascMask);
        }
    }
}

__attribute__((target("avx2")))
static void nva_sort_i32_le128_avx2(int32_t* dst, int64_t n) {
    alignas(32) int32_t tmp[128];
    int64_t i = 0;
    for (; i < n; ++i) tmp[i] = dst[i];
    for (; i < 128; ++i) tmp[i] = INT_MAX;
    __m256i v[16];
    for (int g = 0; g < 16; ++g) {
        v[g] = _mm256_load_si256(reinterpret_cast<const __m256i*>(tmp + g * 8));
    }
    nva_bitonic_stage128<16, 2, 1>(v);
    nva_bitonic_stage128<16, 4, 2>(v); nva_bitonic_stage128<16, 4, 1>(v);
    nva_bitonic_stage128<16, 8, 4>(v); nva_bitonic_stage128<16, 8, 2>(v);
    nva_bitonic_stage128<16, 8, 1>(v);
    nva_bitonic_stage128<16, 16, 8>(v); nva_bitonic_stage128<16, 16, 4>(v);
    nva_bitonic_stage128<16, 16, 2>(v); nva_bitonic_stage128<16, 16, 1>(v);
    nva_bitonic_stage128<16, 32, 16>(v); nva_bitonic_stage128<16, 32, 8>(v);
    nva_bitonic_stage128<16, 32, 4>(v); nva_bitonic_stage128<16, 32, 2>(v);
    nva_bitonic_stage128<16, 32, 1>(v);
    nva_bitonic_stage128<16, 64, 32>(v); nva_bitonic_stage128<16, 64, 16>(v);
    nva_bitonic_stage128<16, 64, 8>(v); nva_bitonic_stage128<16, 64, 4>(v);
    nva_bitonic_stage128<16, 64, 2>(v); nva_bitonic_stage128<16, 64, 1>(v);
    nva_bitonic_stage128<16, 128, 64>(v); nva_bitonic_stage128<16, 128, 32>(v);
    nva_bitonic_stage128<16, 128, 16>(v); nva_bitonic_stage128<16, 128, 8>(v);
    nva_bitonic_stage128<16, 128, 4>(v); nva_bitonic_stage128<16, 128, 2>(v);
    nva_bitonic_stage128<16, 128, 1>(v);
    for (int g = 0; g < 16; ++g) {
        _mm256_store_si256(reinterpret_cast<__m256i*>(tmp + g * 8), v[g]);
    }
    for (i = 0; i < n; ++i) dst[i] = tmp[i];
    _mm256_zeroupper();
}
#endif

extern "C" void* jit_array_sort(void* arrPtr) {
    JITArray* arr = jit_simd_array_arg(arrPtr);
    if (!arr) jit_raise_runtime_error("sort requires an array receiver");
    int64_t n = arr->size;
    if (n <= 1) return arrPtr;
    if (arr->elemType == JIT_ARRAY_PACKED_INT) {
        int32_t* dst = reinterpret_cast<int32_t*>(arr->data);
        if (n <= 64) {
#if defined(__x86_64__) || defined(_M_X64)
            if (nevaarize::hasSIMD(nevaarize::SIMDLevel::AVX2)) {
                if (n <= 32) nva_sort_i32_le32_avx2(dst, n);
                else nva_sort_i32_le64_avx2(dst, n);
                return arrPtr;
            }
#endif
            if (n <= 32) {
                for (int64_t i = 1; i < n; ++i) {
                    int32_t key = dst[i];
                    int32_t* hole = dst + i;
                    const int32_t* begin = dst;
                    while (hole > begin && hole[-1] > key) {
                        *hole = hole[-1];
                        --hole;
                    }
                    *hole = key;
                }
            } else {
                std::sort(dst, dst + n);
            }
        } else if (n <= 128) {
#if defined(__x86_64__) || defined(_M_X64)
            if (nevaarize::hasSIMD(nevaarize::SIMDLevel::AVX2)) {
                nva_sort_i32_le128_avx2(dst, n);
                return arrPtr;
            }
#endif
            std::sort(dst, dst + n);
        } else {
            int32_t stackScratch[2048];
            std::vector<int32_t> heapScratch;
            int32_t* scratch = stackScratch;
            if (n > 2048) {
                heapScratch.resize(static_cast<size_t>(n));
                scratch = heapScratch.data();
            }
            int32_t* src = dst;
            int32_t* out = scratch;
            for (int shift = 0; shift < 32; shift += 8) {
                uint32_t counts[256] = {};
                for (int64_t i = 0; i < n; ++i) {
                    uint32_t key = static_cast<uint32_t>(src[i]) ^ 0x80000000u;
                    ++counts[(key >> shift) & 0xFFu];
                }
                uint32_t pos = 0;
                for (uint32_t b = 0; b < 256; ++b) {
                    uint32_t c = counts[b];
                    counts[b] = pos;
                    pos += c;
                }
                for (int64_t i = 0; i < n; ++i) {
                    uint32_t key = static_cast<uint32_t>(src[i]) ^ 0x80000000u;
                    uint32_t bucket = (key >> shift) & 0xFFu;
                    out[counts[bucket]++] = src[i];
                }
                int32_t* swap = src;
                src = out;
                out = swap;
            }
            if (src != dst) {
                for (int64_t i = 0; i < n; ++i) dst[i] = src[i];
            }
        }
        return arrPtr;
    }
    if (arr->elemType == 0) {
        int64_t* dst = arr->data;
        std::sort(dst, dst + n);
        return arrPtr;
    }
    if (arr->elemType == 1) {
        std::vector<double> vals(static_cast<size_t>(n));
        for (int64_t i = 0; i < n; ++i) {
            double v = 0.0;
            std::memcpy(&v, &arr->data[i], sizeof(double));
            vals[static_cast<size_t>(i)] = v;
        }
        std::sort(vals.begin(), vals.end());
        for (int64_t i = 0; i < n; ++i) {
            std::memcpy(&arr->data[i], &vals[static_cast<size_t>(i)], sizeof(double));
        }
        return arrPtr;
    }
    jit_raise_runtime_error("sort requires a homogeneous numeric array");
    return nullptr;
}

extern "C" void* jit_simd_add_scalar(void* arrayPtr, int64_t value, int64_t type) {
    return jit_simd_affine(arrayPtr, 1, 0, static_cast<uint64_t>(value), type);
}

extern "C" int64_t jit_simd_sum_loop(int64_t n) {
    JITExecutionGuard guard;
    return nevaarize::simdSumLoop(n);
}

/**
 * FFI bridge: Parse a CSV file from JIT-compiled code.
 * Returns a JITArray of JITArrays (rows of string pointers).
 * Each cell is a jit_alloc_string data pointer.
 */
static void* jit_csv_rows_to_array_try(const nevaarize::Value& result, bool& failed) {
    if (!result.isArray() || !result.arrayVal || result.arrayVal->empty()) {
        void* empty = jit_try_alloc_typed_array(0, 0);
        if (!empty) failed = true;
        return empty;
    }
    size_t numRows = result.arrayVal->size();
    void* outerArr = jit_try_alloc_typed_array(static_cast<int64_t>(numRows), 5);
    if (!outerArr) { failed = true; return nullptr; }
    int64_t* outerData = static_cast<int64_t*>(outerArr);
    size_t i = 0;
    for (const auto& row : *result.arrayVal) {
        if (!row.isArray() || !row.arrayVal) {
            void* empty = jit_try_alloc_typed_array(0, 4);
            if (!empty) { failed = true; return nullptr; }
            outerData[i++] = reinterpret_cast<int64_t>(empty);
            continue;
        }
        size_t numCols = row.arrayVal->size();
        void* innerArr = jit_try_alloc_typed_array(static_cast<int64_t>(numCols), 4);
        if (!innerArr) { failed = true; return nullptr; }
        int64_t* innerData = static_cast<int64_t*>(innerArr);
        size_t j = 0;
        for (const auto& cell : *row.arrayVal) {
            const char* data = "";
            size_t length = 0;
            if (cell.isString() && cell.stringVal) {
                data = cell.stringVal->data();
                length = cell.stringVal->size();
            }
            void* strPtr = jit_try_alloc_string_copy(data, length);
            if (!strPtr) { failed = true; return nullptr; }
            innerData[j++] = reinterpret_cast<int64_t>(strPtr);
        }
        outerData[i++] = reinterpret_cast<int64_t>(innerArr);
    }
    return outerArr;
}

extern "C" void* jit_csv_parse_file(const char* path) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ)) {
        return jit_alloc_array(0);
    }
    void* output = nullptr;
    bool failed = false;
    {
        std::string pathStr = jitStringArg(path);
        auto result = nevaarize::stdlib::parseCSVFile(pathStr, jit_csv_source_dir);
        output = jit_csv_rows_to_array_try(result, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting CSV rows");
    return output;
}

/**
 * FFI bridge: Parse a CSV string from JIT-compiled code.
 */
extern "C" void* jit_csv_parse_string(const char* csvContent) {
    JITExecutionGuard guard;
    if (!csvContent) return jit_alloc_array(0);
    void* output = nullptr;
    bool failed = false;
    {
        std::string content = jitStringArg(csvContent);
        auto result = nevaarize::stdlib::parseCSVString(content);
        output = jit_csv_rows_to_array_try(result, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting CSV rows");
    return output;
}

static JITValueResult jit_value_to_result_try(const nevaarize::Value& val, bool& failed) {
    JITValueResult res;
    if (failed) return res;
    if (val.isNil()) {
        res.ptr = nullptr;
        res.type = 3;
    } else if (val.isInt()) {
        res.ptr = reinterpret_cast<void*>(val.intVal);
        res.type = 0;
    } else if (val.isFloat()) {
        union { double d; void* p; } u;
        u.d = val.floatVal;
        res.ptr = u.p;
        res.type = 1;
    } else if (val.isBool()) {
        res.ptr = reinterpret_cast<void*>(val.boolVal ? 1 : 0);
        res.type = 2;
    } else if (val.isString() && val.stringVal) {
        void* str = jit_try_alloc_string_copy(val.stringVal->data(), val.stringVal->size());
        if (!str) { failed = true; return {}; }
        res.ptr = str;
        res.type = 4;
    } else if (val.isArray() && val.arrayVal) {
        void* arr = jit_try_alloc_typed_array(static_cast<int64_t>(val.arrayVal->size()), 255);
        if (!arr) { failed = true; return {}; }
        for (size_t i = 0; i < val.arrayVal->size(); ++i) {
            JITValueResult child = jit_value_to_result_try((*val.arrayVal)[i], failed);
            if (failed) return {};
            arr = jit_array_set_typed(arr, static_cast<int64_t>(i), reinterpret_cast<int64_t>(child.ptr), child.type);
        }
        res.ptr = arr;
        res.type = 5;
    } else if (val.isMap() && val.mapVal) {
        void* mapData = jit_try_alloc_map(static_cast<int64_t>(val.mapVal->entries.size()));
        if (!mapData) { failed = true; return {}; }
        for (const auto& [k, v] : val.mapVal->entries) {
            JITValueResult keyRes = jit_value_to_result_try(k, failed);
            if (failed) return {};
            JITValueResult valRes = jit_value_to_result_try(v, failed);
            if (failed) return {};
            mapData = jit_map_set_typed(mapData, reinterpret_cast<int64_t>(keyRes.ptr),
                                        reinterpret_cast<int64_t>(valRes.ptr), keyRes.type, valRes.type);
        }
        res.ptr = mapData;
        res.type = 6;
    } else {
        res.ptr = nullptr;
        res.type = 3;
    }
    return res;
}

/**
 * FFI bridge: Parse a JSON file from JIT-compiled code.
 */
extern "C" void* jit_json_parse_file(const char* path, int64_t* typePtr) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ)) {
        if (typePtr) *typePtr = 3;
        return nullptr;
    }
    JITValueResult res{nullptr, 3};
    bool failed = false;
    {
        std::string pathStr = jitStringArg(path);
        auto result = nevaarize::stdlib::parseJSONFile(pathStr, jit_json_source_dir);
        res = jit_value_to_result_try(result, failed);
    }
    if (failed) jit_raise_runtime_error("Out of memory converting JSON result");
    if (typePtr) *typePtr = res.type;
    return res.ptr;
}

/**
 * FFI bridge: Parse a JSON string from JIT-compiled code.
 */
extern "C" void* jit_json_parse_string(const char* content, int64_t* typePtr) {
    JITExecutionGuard guard;
    const char* data = nullptr;
    size_t length = 0;
    jitExtractString(const_cast<char*>(content), data, length);
    JITValueResult res = jitJsonParseStringDirect(data ? data : "", length);
    if (typePtr) *typePtr = res.type;
    return res.ptr;
}

// --- IO Module Bridges ---
static std::string jitResolveIOPath(const char* path) {
    std::string pathStr = jitStringArg(path);
    if (!nevaarize::path_util::isAbsolute(pathStr) && !jit_csv_source_dir.empty()) {
        pathStr = nevaarize::path_util::joinPath(jit_csv_source_dir, pathStr);
    }
    return pathStr;
}

