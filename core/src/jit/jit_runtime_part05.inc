static std::shared_ptr<JITTask> lookup_task(void* ptr) {
    return TaskRegistry::instance().lookup(ptr);
}

static bool is_valid_task(void* ptr) {
    return lookup_task(ptr) != nullptr;
}


template <typename AllocFn>
static void* cloneStringWithAllocator(const char* str, AllocFn&& allocFn) {
    if (!str) return nullptr;
    size_t len = std::strlen(str);
    if (len >= (1ull << 62)) return nullptr;
    size_t totalBytes = jit_string_alloc_bytes(static_cast<int64_t>(len));
    void* mem = allocFn(totalBytes);
    if (!mem) return nullptr;
    JITString* s = reinterpret_cast<JITString*>(mem);
    s->magic = JIT_STRING_MAGIC;
    s->padding = 0;
    s->capacity = static_cast<int64_t>(len);
    s->length = static_cast<int64_t>(len);
    std::memcpy(s->data, str, len);
    s->data[len] = '\0';
    return s->data;
}

template <typename AllocFn>
static void* cloneValueWithContext(void* ptr, int64_t type, AllocFn& allocFn,
                                   std::unordered_map<uint64_t, void*>& memo, bool& failed) {
    if (failed) return nullptr;
    if (!ptr) return nullptr;
    if (nevaarize::SharedMemoryRegion::instance().isPermanent(ptr)) {
        return ptr;
    }
    uint64_t memoKey = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(ptr)) ^
        (static_cast<uint64_t>(static_cast<uint8_t>(type)) << 56);
    auto memoIt = memo.find(memoKey);
    if (memoIt != memo.end()) return memoIt->second;

    if (type == 4) {
        JITString* s = jit_string_from_data_checked(ptr);
        if (s) {
            size_t totalBytes = jit_string_alloc_bytes(s->length);
            void* mem = allocFn(totalBytes);
            if (!mem) { failed = true; return nullptr; }
            JITString* cloned = reinterpret_cast<JITString*>(mem);
            cloned->magic = JIT_STRING_MAGIC;
            cloned->padding = 0;
            cloned->capacity = s->length;
            cloned->length = s->length;
            std::memcpy(cloned->data, s->data, static_cast<size_t>(s->length));
            cloned->data[s->length] = '\0';
            memo.emplace(memoKey, cloned->data);
            return cloned->data;
        }
    } else if (type == 5) {
        JITArray* arr = jit_array_from_data_checked(ptr);
        if (arr) {
            int64_t cap = arr->capacity > arr->size ? arr->capacity : arr->size;
            if (cap < 8) cap = 8;
            if (cap > (1ll << 40)) { failed = true; return nullptr; }
            size_t totalBytes = jit_array_alloc_bytes(cap, arr->elemType);
            void* mem = allocFn(totalBytes);
            if (!mem) { failed = true; return nullptr; }
            std::memset(mem, 0, totalBytes);
            JITArray* cloned = reinterpret_cast<JITArray*>(mem);
            cloned->magic = JIT_ARRAY_MAGIC;
            cloned->elemType = arr->elemType;
            cloned->capacity = cap;
            cloned->size = arr->size > 0 ? arr->size : 0;
            memo.emplace(memoKey, cloned->data);
            if (arr->elemType == JIT_ARRAY_PACKED_INT) {
                if (arr->size > 0) {
                    std::memcpy(cloned->data, arr->data,
                                static_cast<size_t>(arr->size) * sizeof(int32_t));
                }
                return cloned->data;
            }
            bool mixed = arr->elemType == 255u;
            uint8_t* dstTags = mixed ? jit_array_type_tags(cloned) : nullptr;
            for (int64_t i = 0; i < arr->size; ++i) {
                uint8_t et = jit_array_elem_type(arr, i);
                int64_t val = jit_array_load_value(arr, i);
                if (mixed) dstTags[i] = et;
                if (et == 4 || et == 5 || et == 6 || et == 7) {
                    void* child = cloneValueWithContext(
                        reinterpret_cast<void*>(static_cast<intptr_t>(val)),
                        static_cast<int64_t>(et), allocFn, memo, failed);
                    if (failed) return nullptr;
                    cloned->data[i] = reinterpret_cast<int64_t>(child);
                } else {
                    cloned->data[i] = val;
                }
            }
            return cloned->data;
        }
    } else if (type == 6) {
        JITMap* map = jit_map_from_entries_checked(ptr);
        if (map) {
            if (map->capacity <= 0 || map->capacity > (1ll << 34)) {
                failed = true;
                return nullptr;
            }
            size_t totalBytes = sizeof(JITMap) + (map->capacity - 1) * sizeof(JITMapEntry);
            void* mem = allocFn(totalBytes);
            if (!mem) { failed = true; return nullptr; }
            std::memset(mem, 0, totalBytes);
            JITMap* cloned = reinterpret_cast<JITMap*>(mem);
            cloned->magic = JIT_MAP_MAGIC;
            cloned->padding = map->padding & JIT_MAP_REF_FLAG;
            cloned->capacity = map->capacity;
            cloned->size = map->size;
            memo.emplace(memoKey, cloned->entries);
            for (int64_t i = 0; i < map->capacity; ++i) {
                JITMapEntry entry = map->entries[i];
                if (entry.state == 1) {
                    int8_t kt = entry.keyType;
                    if (kt == 4 || kt == 5 || kt == 6 || kt == 7) {
                        void* child = cloneValueWithContext(
                            reinterpret_cast<void*>(static_cast<intptr_t>(entry.key)),
                            static_cast<int64_t>(kt), allocFn, memo, failed);
                        if (failed) return nullptr;
                        entry.key = reinterpret_cast<int64_t>(child);
                    }
                    int8_t vt = entry.valType;
                    if (vt == 4 || vt == 5 || vt == 6 || vt == 7) {
                        void* child = cloneValueWithContext(
                            reinterpret_cast<void*>(static_cast<intptr_t>(entry.value)),
                            static_cast<int64_t>(vt), allocFn, memo, failed);
                        if (failed) return nullptr;
                        entry.value = reinterpret_cast<int64_t>(child);
                    }
                }
                cloned->entries[i] = entry;
            }
            return cloned->entries;
        }
    } else if (type == 7) {
        JITStruct* st = reinterpret_cast<JITStruct*>(static_cast<char*>(ptr) - offsetof(JITStruct, fields));
        if (st->magic == JIT_STRUCT_MAGIC) {
            size_t count = st->numFields > 0 ? static_cast<size_t>(st->numFields) : 1;
            size_t totalBytes = sizeof(JITStruct) + (count - 1) * sizeof(JITStructField);
            void* mem = allocFn(totalBytes);
            if (!mem) { failed = true; return nullptr; }
            std::memset(mem, 0, totalBytes);
            JITStruct* cloned = reinterpret_cast<JITStruct*>(mem);
            cloned->magic = JIT_STRUCT_MAGIC;
            cloned->numFields = st->numFields;
            cloned->reserved = st->reserved;
            memo.emplace(memoKey, cloned->fields);
            for (size_t i = 0; i < count; ++i) {
                int64_t ft = st->fields[i].type;
                cloned->fields[i].type = ft;
                if (ft == 4 || ft == 5 || ft == 6 || ft == 7) {
                    void* child = cloneValueWithContext(
                        reinterpret_cast<void*>(static_cast<intptr_t>(st->fields[i].value)),
                        ft, allocFn, memo, failed);
                    if (failed) return nullptr;
                    cloned->fields[i].value = reinterpret_cast<int64_t>(child);
                } else {
                    cloned->fields[i].value = st->fields[i].value;
                }
            }
            return cloned->fields;
        }
    }
    return ptr;
}

template <typename AllocFn>
static void* cloneValueWithAllocator(void* ptr, int64_t type, AllocFn&& allocFn, bool& failed) {
    failed = false;
    auto alloc = std::forward<AllocFn>(allocFn);
    std::unordered_map<uint64_t, void*> memo;
    return cloneValueWithContext(ptr, type, alloc, memo, failed);
}

static void* cloneForTaskArena(JITTask& task, void* ptr, int64_t type, bool& failed) {
    std::lock_guard<std::mutex> lock(task.arenaMutex);
    return cloneValueWithAllocator(ptr, type, [&task](size_t bytes) {
        return nevaarize::allocateSharedTracked(bytes, task.sharedBlocks);
    }, failed);
}

static void* cloneStringForTaskArena(JITTask& task, const char* str) {
    std::lock_guard<std::mutex> lock(task.arenaMutex);
    return cloneStringWithAllocator(str, [&task](size_t bytes) {
        return nevaarize::allocateSharedTracked(bytes, task.sharedBlocks);
    });
}

static void* cloneToLocalGC(void* ptr, int64_t type, bool& failed) {
    return cloneValueWithAllocator(ptr, type, [](size_t bytes) -> void* {
        return jitGC.allocate(bytes);
    }, failed);
}


static JITTaskResult executeAsyncWorker(const std::shared_ptr<JITTask>& task,
                                          JITCompiledFunc fn,
                                          const int64_t* rawArgs,
                                          int64_t argCount) {
    AsyncWorkerGCScope workerGc;
    bool prevInJit = in_jit_execution;
    in_jit_execution = true;
    int64_t prevCallDepth = jit_call_depth;
    jit_call_depth = 0;
    void* prevExFrame = current_exception_frame;
    current_exception_frame = nullptr;
    JITTaskResult result;
    jmp_buf env;
    current_async_task_env = &env;
    if (setjmp(env) == 0) {
        try {
            JITExceptionValue ret = fn(rawArgs, argCount);
            int64_t safeVal = ret.val;
            bool cloneFailed = false;
            if (ret.type == 4 || ret.type == 5 || ret.type == 6 || ret.type == 7) {
                safeVal = reinterpret_cast<int64_t>(
                    cloneForTaskArena(*task, reinterpret_cast<void*>(ret.val), ret.type, cloneFailed)
                );
            }
            if (cloneFailed) {
                result.hasError = true;
                result.errorType = 4;
                void* msg = jit_alloc_immortal_string("Out of memory while returning async result");
                result.errorVal = reinterpret_cast<int64_t>(msg);
                if (!result.errorVal) result.errorType = 3;
                result.errorMsg = "Out of memory while returning async result";
            } else {
                result.val = safeVal;
                result.type = ret.type;
                result.hasError = false;
            }
        } catch (const std::exception& e) {
            result.hasError = true;
            result.errorType = 4;
            void* msg = cloneStringForTaskArena(*task, e.what());
            if (!msg) msg = jit_alloc_immortal_string(e.what());
            result.errorVal = reinterpret_cast<int64_t>(msg);
            if (!result.errorVal) result.errorType = 3;
            result.errorMsg = e.what();
        } catch (...) {
            result.hasError = true;
            result.errorType = 4;
            void* msg = cloneStringForTaskArena(*task, "Unknown runtime exception in async task");
            if (!msg) msg = jit_alloc_immortal_string("Unknown runtime exception in async task");
            result.errorVal = reinterpret_cast<int64_t>(msg);
            if (!result.errorVal) result.errorType = 3;
            result.errorMsg = "Unknown runtime exception in async task";
        }
    } else {
        result.hasError = true;
        if (current_exception_type == 4 || current_exception_type == 5 ||
            current_exception_type == 6 || current_exception_type == 7) {
            bool cloneFailed = false;
            void* cloned = cloneForTaskArena(
                *task, reinterpret_cast<void*>(current_exception_val), current_exception_type, cloneFailed);
            if (cloneFailed) {
                void* msg = jit_alloc_immortal_string("Out of memory while cloning async exception");
                result.errorType = 4;
                result.errorVal = reinterpret_cast<int64_t>(msg);
                if (!result.errorVal) result.errorType = 3;
                result.errorMsg = "Out of memory while cloning async exception";
            } else {
                result.errorType = current_exception_type;
                result.errorVal = reinterpret_cast<int64_t>(cloned);
            }
        } else {
            result.errorType = current_exception_type;
            result.errorVal = current_exception_val;
        }
        if (current_exception_type == 4 && current_exception_val != 0) {
            JITString* s = reinterpret_cast<JITString*>(
                reinterpret_cast<char*>(current_exception_val) - offsetof(JITString, data));
            result.errorMsg = std::string(s->data, s->length);
        } else if (result.errorMsg.empty()) {
            result.errorMsg = "Task threw exception: " + nevaarize::formatDecimal(current_exception_val);
        }
        result.errorTrace = std::move(jit_async_diagnostic_trace);
        jit_async_diagnostic_trace.clear();
    }
    current_async_task_env = nullptr;
    current_exception_frame = prevExFrame;
    jit_call_depth = prevCallDepth;
    in_jit_execution = prevInJit;
    return result;
}

extern "C" void* jit_async_spawn(void* funcPtr) {
    JITExecutionGuard guard;
    if (!funcPtr) jit_raise_runtime_error("Invalid async function pointer");
    auto fn = reinterpret_cast<JITCompiledFunc>(funcPtr);
    void* taskPtr = nullptr;
    bool poolStopping = false;
    {
        auto task = std::make_shared<JITTask>();
        TaskRegistry::instance().insert(task.get(), task);
        task->runFn = fn;
        task->argCount = 0;
        if (nevaarize::ThreadPool::instance().submit([task]() {
                task->complete(executeAsyncWorker(task, task->runFn, task->taskArgs(), task->argCount));
            })) {
            taskPtr = static_cast<void*>(task.get());
        } else {
            TaskRegistry::instance().erase(task.get());
            poolStopping = true;
        }
    }
    if (poolStopping) jit_raise_runtime_error("Async worker pool is stopping");
    return taskPtr;
}

extern "C" void* jit_async_spawn_multi(void* funcPtr, const int64_t* argsBuf, int64_t argCount) {
    JITExecutionGuard guard;
    if (!funcPtr) jit_raise_runtime_error("Invalid async function pointer");
    if (argCount < 0 || argCount > 1024) jit_raise_runtime_error("Invalid async argument count");
    void* taskPtr = nullptr;
    bool cloneFailed = false;
    bool poolStopping = false;
    {
        auto task = std::make_shared<JITTask>();
        if (argCount > 0 && argsBuf) {
            int64_t* destination = task->prepareArgs(argCount);
            for (int64_t i = 0; i < argCount; ++i) {
                int64_t v = argsBuf[2 * i];
                int64_t t = argsBuf[2 * i + 1];
                if (t == 4 || t == 5 || t == 6 || t == 7) {
                    bool failed = false;
                    void* cloned = cloneForTaskArena(*task, reinterpret_cast<void*>(v), t, failed);
                    if (failed) {
                        cloneFailed = true;
                        break;
                    }
                    v = reinterpret_cast<int64_t>(cloned);
                }
                destination[2 * static_cast<size_t>(i)] = v;
                destination[2 * static_cast<size_t>(i) + 1] = t;
            }
        }
        if (!cloneFailed) {
            auto fn = reinterpret_cast<JITCompiledFunc>(funcPtr);
            task->runFn = fn;
            TaskRegistry::instance().insert(task.get(), task);
            if (!nevaarize::ThreadPool::instance().submit([task]() {
                    task->complete(executeAsyncWorker(task, task->runFn, task->taskArgs(), task->argCount));
                })) {
                TaskRegistry::instance().erase(task.get());
                poolStopping = true;
            } else {
                taskPtr = static_cast<void*>(task.get());
            }
        }
    }
    if (cloneFailed) jit_raise_runtime_error("Out of memory while cloning async arguments");
    if (poolStopping) jit_raise_runtime_error("Async worker pool is stopping");
    return taskPtr;
}

extern "C" void* jit_async_spawn_with_arg(void* funcPtr, int64_t argVal, int64_t argType) {
    int64_t pair[2] = {argVal, argType};
    return jit_async_spawn_multi(funcPtr, pair, 1);
}

extern "C" JITExceptionValue jit_await_task(void* taskPtr) {
    JITExecutionGuard guard;
    bool hasDirectFallback = false;
    bool shouldThrow = false;
    bool oomFailure = false;
    int64_t throwVal = 0;
    int64_t throwType = 0;
    int64_t localVal = 0;
    int64_t localType = 0;
    std::string asyncTrace;

    {
        std::shared_ptr<JITTask> task = lookup_task(taskPtr);
        if (!task) {
            hasDirectFallback = true;
        } else {
            auto& pool = nevaarize::ThreadPool::instance();
            if (!task->done.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            while (!task->done.load(std::memory_order_acquire)) {
                pool.ensureDeadlockRelief();
                std::unique_lock<std::mutex> lock(task->stateMutex);
                task->hasWaiter = true;
                task->stateCv.wait_for(lock, std::chrono::milliseconds(1), [&task]() {
                    return task->done.load(std::memory_order_acquire);
                });
            }
            JITTaskResult res;
            {
                std::lock_guard<std::mutex> lock(task->stateMutex);
                res = std::move(task->result);
            }
            asyncTrace = std::move(res.errorTrace);

            if (!res.hasError) {
                localVal = res.val;
                if (res.type == 4 || res.type == 5 || res.type == 6 || res.type == 7) {
                    bool failed = false;
                    void* cloned = cloneToLocalGC(reinterpret_cast<void*>(res.val), res.type, failed);
                    if (failed) {
                        oomFailure = true;
                    } else {
                        localVal = reinterpret_cast<int64_t>(cloned);
                    }
                }
                localType = res.type;
            } else {
                shouldThrow = true;
                throwVal = res.errorVal;
                throwType = res.errorType;
                if (res.errorType == 4 || res.errorType == 5 || res.errorType == 6 || res.errorType == 7) {
                    if (nevaarize::SharedMemoryRegion::instance().contains(reinterpret_cast<const void*>(res.errorVal))) {
                        bool failed = false;
                        void* cloned = cloneToLocalGC(reinterpret_cast<void*>(res.errorVal), res.errorType, failed);
                        if (failed) {
                            oomFailure = true;
                        } else {
                            throwVal = reinterpret_cast<int64_t>(cloned);
                        }
                    }
                }
                if (throwType == 4 && throwVal == 0) throwType = 3;
            }

            {
                std::lock_guard<std::mutex> lock(task->arenaMutex);
                nevaarize::SharedMemoryRegion::instance().freeTrackedBatch(task->sharedBlocks);
            }
            {
                TaskRegistry::instance().erase(task.get());
            }
        }
    } // Ensure task and res destructors run before any longjmp-based throw

    if (oomFailure) jit_raise_runtime_error("Out of memory while receiving async result");
    if (hasDirectFallback) {
        return {reinterpret_cast<int64_t>(taskPtr), 0};
    }
    if (shouldThrow) {
        if (!asyncTrace.empty()) jit_pending_diagnostic_trace = std::move(asyncTrace);
        jit_throw_from_runtime(throwVal, throwType);
    }
    return {localVal, localType};
}

extern "C" int64_t jit_is_task(void* taskPtr) {
    return is_valid_task(taskPtr) ? 1 : 0;
}

extern "C" void* jit_task_status(void* taskPtr) {
    JITExecutionGuard guard;
    const char* label = "invalid";
    {
        std::shared_ptr<JITTask> task = lookup_task(taskPtr);
        if (task) {
            label = task->done.load(std::memory_order_acquire) ? "ready" : "pending";
        }
    }
    void* result = jit_try_alloc_string_copy(label, std::strlen(label));
    if (!result) jit_raise_runtime_error("Out of memory while allocating string");
    return result;
}

extern "C" void jit_task_free(void* taskPtr) {
    JITExecutionGuard guard;
    if (!taskPtr) return;
    JITTask* task = static_cast<JITTask*>(taskPtr);
    TaskRegistry::instance().erase(task);
}

extern "C" [[noreturn]] void jit_throw_arithmetic_error(int64_t isOverflow) {
    JITExecutionGuard guard;
    const char* msg = isOverflow ? "Signed integer division overflow" : "Division by zero";
    void* s = jit_alloc_immortal_string(msg);
    jit_throw_from_runtime(reinterpret_cast<int64_t>(s), 4);
}

// Check if an AST node is statically known to be an Int
