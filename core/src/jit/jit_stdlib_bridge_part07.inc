extern "C" int64_t jit_ai_load_model(const char* path) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ)) return -1;
    if (!path) return -1;
    std::string pathStr = jitStringArg(path);
    if (!nevaarize::path_util::isAbsolute(pathStr) && !jit_csv_source_dir.empty()) {
        std::string full = nevaarize::path_util::joinPath(jit_csv_source_dir, pathStr);
        if (nevaarize::path_util::exists(full)) {
            pathStr = full;
        }
    }
    auto model = nevaarize::Model::load(pathStr);
    if (!model) return -1;
    int64_t id = jit_ai_next_model_id++;
    jit_ai_models[id] = model;
    return id;
}

extern "C" int64_t jit_ai_save_model(int64_t modelId, const char* path) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_WRITE)) return 0;
    if (!path) return 0;
    auto it = jit_ai_models.find(modelId);
    if (it == jit_ai_models.end()) return 0;
    std::string pathStr = jitStringArg(path);
    if (!nevaarize::path_util::isAbsolute(pathStr) && !jit_csv_source_dir.empty()) {
        pathStr = nevaarize::path_util::joinPath(jit_csv_source_dir, pathStr);
    }
    std::string parent = nevaarize::path_util::parentPath(pathStr);
    if (!parent.empty()) {
        nevaarize::path_util::createDirectories(parent);
    }
    return it->second->save(pathStr) ? 1 : 0;
}

extern "C" void* jit_ai_get_model_info(int64_t modelId) {
    JITExecutionGuard guard;
    void* arrPtr = jit_alloc_array(5);
    auto it = jit_ai_models.find(modelId);
    if (it == jit_ai_models.end()) return arrPtr;
    auto& m = it->second;
    JITArray* arr = jitRequireArray(arrPtr);
    arr->data[0] = static_cast<int64_t>(m->getInputSize());
    arr->data[1] = static_cast<int64_t>(m->getOutputSize());
    arr->data[2] = static_cast<int64_t>(m->getEpoch());
    double loss = m->getFinalLoss();
    uint64_t lossBits;
    std::memcpy(&lossBits, &loss, sizeof(double));
    arr->data[3] = static_cast<int64_t>(lossBits);
    arr->data[4] = m->isTrained() ? 1 : 0;
    return arrPtr;
}

extern "C" int64_t jit_ai_model_num_layers(int64_t modelId) {
    JITExecutionGuard guard;
    auto it = jit_ai_models.find(modelId);
    if (it == jit_ai_models.end()) return 0;
    return static_cast<int64_t>(it->second->numLayers());
}

extern "C" void* jit_ai_predict(int64_t modelId, void* inputPtr) {
    JITExecutionGuard guard;
    auto it = jit_ai_models.find(modelId);
    if (it == jit_ai_models.end() || !inputPtr) return jit_alloc_typed_array(0, 1);
    JITArray* inArr = jitRequireArray(inputPtr);
    if (inArr->size == 0) return jit_alloc_typed_array(0, 1);

    if (inArr->elemType == 5 || (inArr->size > 0 && inArr->elemType == 0 && inArr->data[0] != 0)) {
        void* firstElem = reinterpret_cast<void*>(inArr->data[0]);
        JITArray* checkSub = jitRequireArray(firstElem);
        if (checkSub->magic == JIT_ARRAY_MAGIC) {
            void* batchOutPtr = nullptr;
            bool oom = false;
            {
                batchOutPtr = jit_try_alloc_typed_array(inArr->size, 5);
                if (!batchOutPtr) {
                    oom = true;
                } else {
                    JITArray* batchOut = jit_array_from_data_checked(batchOutPtr);
                    for (int64_t b = 0; b < inArr->size; ++b) {
                        void* subPtr = reinterpret_cast<void*>(jit_array_load_value(inArr, b));
                        if (!subPtr) continue;
                        JITArray* subArr = jitRequireArray(subPtr);
                        std::vector<float> sample(subArr->size);
                        for (int64_t i = 0; i < subArr->size; ++i) {
                            sample[i] = static_cast<float>(jit_get_array_num(subArr, i));
                        }
                        auto out = it->second->predict(sample);
                        void* rowOutPtr = jit_try_alloc_typed_array(out.size(), 1);
                        if (!rowOutPtr) {
                            oom = true;
                            break;
                        }
                        JITArray* rowOut = jit_array_from_data_checked(rowOutPtr);
                        for (size_t i = 0; i < out.size(); ++i) {
                            jit_set_array_float(rowOut, i, static_cast<double>(out[i]));
                        }
                        batchOut->data[b] = reinterpret_cast<int64_t>(rowOutPtr);
                    }
                }
            }
            if (oom) jit_raise_runtime_error("Out of memory while allocating array");
            return batchOutPtr;
        }
    }

    void* outArrPtr = nullptr;
    {
        std::vector<float> input(inArr->size);
        for (int64_t i = 0; i < inArr->size; ++i) {
            input[i] = static_cast<float>(jit_get_array_num(inArr, i));
        }
        auto output = it->second->predict(input);
        outArrPtr = jit_try_alloc_typed_array(output.size(), 1);
        if (outArrPtr) {
            JITArray* outArr = jit_array_from_data_checked(outArrPtr);
            for (size_t i = 0; i < output.size(); ++i) {
                jit_set_array_float(outArr, i, static_cast<double>(output[i]));
            }
        }
    }
    if (!outArrPtr) jit_raise_runtime_error("Out of memory while allocating array");
    return outArrPtr;
}

extern "C" int64_t jit_ai_sequential(void* layersArrPtr) {
    JITExecutionGuard guard;
    if (!layersArrPtr) return -1;
    auto model = std::make_shared<nevaarize::Model>();
    JITArray* outer = jitRequireArray(layersArrPtr);
    for (int64_t i = 0; i < outer->size; ++i) {
        void* layerPtr = reinterpret_cast<void*>(jit_array_load_value(outer, i));
        if (!layerPtr) continue;
        JITArray* layerArr = jitRequireArray(layerPtr);
        if (layerArr->size == 0) continue;
        const char* typeStr = reinterpret_cast<const char*>(jit_array_load_value(layerArr, 0));
        if (!typeStr) continue;
        std::string layerType(typeStr);
        nevaarize::Layer layer;
        layer.type = nevaarize::stringToLayerType(layerType);
        if (layerType == "linear" && layerArr->size >= 3) {
            layer.inputSize = static_cast<size_t>(jit_get_array_num(layerArr, 1));
            layer.outputSize = static_cast<size_t>(jit_get_array_num(layerArr, 2));
        } else if (layerType == "leakyrelu" && layerArr->size >= 2) {
            layer.param = static_cast<float>(jit_get_array_num(layerArr, 1));
        } else if (layerType == "dropout" && layerArr->size >= 2) {
            layer.param = static_cast<float>(jit_get_array_num(layerArr, 1));
        } else if (layerType == "layernorm" && layerArr->size >= 2) {
            layer.inputSize = static_cast<size_t>(jit_get_array_num(layerArr, 1));
            layer.outputSize = layer.inputSize;
        }
        model->addLayer(layer);
    }
    model->initializeWeights();
    int64_t id = jit_ai_next_model_id++;
    jit_ai_models[id] = model;
    return id;
}

extern "C" uint64_t jit_ai_train(int64_t modelId, void* xDataPtr, void* yDataPtr, void* configPtr) {
    JITExecutionGuard guard;
    auto it = jit_ai_models.find(modelId);
    if (it == jit_ai_models.end() || !xDataPtr || !yDataPtr) return 0;
    auto& model = it->second;
    JITArray* xArr = jitRequireArray(xDataPtr);
    JITArray* yArr = jitRequireArray(yDataPtr);
    JITArray* cArr = configPtr ? jitRequireArray(configPtr) : nullptr;
    std::vector<std::vector<float>> xData;
    for (int64_t i = 0; i < xArr->size; ++i) {
        void* samplePtr = reinterpret_cast<void*>(jit_array_load_value(xArr, i));
        if (samplePtr) {
            JITArray* sampleArr = jit_array_from_data_checked(samplePtr);
            if (!sampleArr) continue;
            std::vector<float> sample(sampleArr->size);
            for (int64_t j = 0; j < sampleArr->size; ++j) {
                sample[j] = static_cast<float>(jit_get_array_num(sampleArr, j));
            }
            xData.push_back(sample);
        }
    }
    std::vector<int> yData;
    for (int64_t i = 0; i < yArr->size; ++i) {
        yData.push_back(static_cast<int>(jit_get_array_num(yArr, i)));
    }
    int epochs = 100;
    float lr = 0.001f;
    std::string optimizer = "adam";
    std::string loss = "crossentropy";
    if (cArr) {
        {
            if (cArr->size >= 1) epochs = static_cast<int>(jit_get_array_num(cArr, 0));
            if (cArr->size >= 2) lr = static_cast<float>(jit_get_array_num(cArr, 1));
            if (cArr->size >= 3) {
                const char* opt = reinterpret_cast<const char*>(jit_array_load_value(cArr, 2));
                if (opt) optimizer = opt;
            }
            if (cArr->size >= 4) {
                const char* l = reinterpret_cast<const char*>(jit_array_load_value(cArr, 3));
                if (l) loss = l;
            }
        }
    }
    model->train(xData, yData, epochs, lr, optimizer, loss, true);
    double finalLoss = model->getFinalLoss();
    uint64_t lossBits;
    std::memcpy(&lossBits, &finalLoss, sizeof(double));
    return lossBits;
}

extern "C" void* jit_ai_leaky_relu(void* aPtr, uint64_t alphaBits) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = jitRequireArray(aPtr);
    double alpha = 0.01;
    if (alphaBits != 0) std::memcpy(&alpha, &alphaBits, sizeof(double));
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < a->size; ++i) {
        double v = jit_get_array_num(a, i);
        jit_set_array_float(res, i, v > 0.0 ? v : alpha * v);
    }
    return resPtr;
}

extern "C" void* jit_ai_gelu(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = jitRequireArray(aPtr);
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    constexpr double sqrt2pi = 0.7978845608;
    constexpr double coef = 0.044715;
    for (int64_t i = 0; i < a->size; ++i) {
        double x = jit_get_array_num(a, i);
        double x3 = x * x * x;
        double val = 0.5 * x * (1.0 + std::tanh(sqrt2pi * (x + coef * x3)));
        jit_set_array_float(res, i, val);
    }
    return resPtr;
}

extern "C" void* jit_ai_silu(void* aPtr) {
    JITExecutionGuard guard;
    if (!aPtr) return jit_alloc_typed_array(0, 1);
    JITArray* a = jitRequireArray(aPtr);
    void* resPtr = jit_alloc_typed_array(a->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < a->size; ++i) {
        double x = jit_get_array_num(a, i);
        jit_set_array_float(res, i, x / (1.0 + std::exp(-x)));
    }
    return resPtr;
}

extern "C" uint64_t jit_ai_mse_loss(void* predPtr, void* targetPtr) {
    JITExecutionGuard guard;
    if (!predPtr || !targetPtr) return 0;
    JITArray* pred = jitRequireArray(predPtr);
    JITArray* tgt = jitRequireArray(targetPtr);
    int64_t n = std::min(pred->size, tgt->size);
    if (n <= 0) return 0;
    double sum = 0.0;
    for (int64_t i = 0; i < n; ++i) {
        double d = jit_get_array_num(pred, i) - jit_get_array_num(tgt, i);
        sum += d * d;
    }
    double loss = sum / static_cast<double>(n);
    uint64_t bits;
    std::memcpy(&bits, &loss, sizeof(double));
    return bits;
}

extern "C" uint64_t jit_ai_l1_loss(void* predPtr, void* targetPtr) {
    JITExecutionGuard guard;
    if (!predPtr || !targetPtr) return 0;
    JITArray* pred = jitRequireArray(predPtr);
    JITArray* tgt = jitRequireArray(targetPtr);
    int64_t n = std::min(pred->size, tgt->size);
    if (n <= 0) return 0;
    double sum = 0.0;
    for (int64_t i = 0; i < n; ++i) {
        sum += std::abs(jit_get_array_num(pred, i) - jit_get_array_num(tgt, i));
    }
    double loss = sum / static_cast<double>(n);
    uint64_t bits;
    std::memcpy(&bits, &loss, sizeof(double));
    return bits;
}

extern "C" uint64_t jit_ai_bce_loss(void* predPtr, void* targetPtr) {
    JITExecutionGuard guard;
    if (!predPtr || !targetPtr) return 0;
    JITArray* pred = jitRequireArray(predPtr);
    JITArray* tgt = jitRequireArray(targetPtr);
    int64_t n = std::min(pred->size, tgt->size);
    if (n <= 0) return 0;
    constexpr double eps = 1e-7;
    double sum = 0.0;
    for (int64_t i = 0; i < n; ++i) {
        double p = std::clamp(jit_get_array_num(pred, i), eps, 1.0 - eps);
        double t = jit_get_array_num(tgt, i);
        sum -= t * std::log(p) + (1.0 - t) * std::log(1.0 - p);
    }
    double loss = sum / static_cast<double>(n);
    uint64_t bits;
    std::memcpy(&bits, &loss, sizeof(double));
    return bits;
}

extern "C" uint64_t jit_ai_cross_entropy_loss(void* predPtr, void* targetPtrOrIdx) {
    JITExecutionGuard guard;
    if (!predPtr) return 0;
    JITArray* pred = jitRequireArray(predPtr);
    if (pred->size == 0) return 0;
    double maxVal = jit_get_array_num(pred, 0);
    for (int64_t i = 1; i < pred->size; ++i) {
        maxVal = std::max(maxVal, jit_get_array_num(pred, i));
    }
    double sum = 0.0;
    std::vector<double> softmaxed(pred->size);
    for (int64_t i = 0; i < pred->size; ++i) {
        softmaxed[i] = std::exp(jit_get_array_num(pred, i) - maxVal);
        sum += softmaxed[i];
    }
    for (int64_t i = 0; i < pred->size; ++i) {
        softmaxed[i] = (sum > 0.0) ? (softmaxed[i] / sum) : 0.0;
    }
    constexpr double eps = 1e-7;
    double loss = 0.0;
    if (targetPtrOrIdx) {
        JITArray* tgt = jit_array_from_data_checked(targetPtrOrIdx);
        if (tgt) {
            int64_t n = std::min(pred->size, tgt->size);
            for (int64_t i = 0; i < n; ++i) {
                double t = jit_get_array_num(tgt, i);
                loss -= t * std::log(std::max(softmaxed[i], eps));
            }
            uint64_t bits;
            std::memcpy(&bits, &loss, sizeof(double));
            return bits;
        }
    }
    int64_t targetIdx = reinterpret_cast<int64_t>(targetPtrOrIdx);
    if (targetIdx >= 0 && targetIdx < pred->size) {
        loss = -std::log(std::max(softmaxed[targetIdx], eps));
    }
    uint64_t bits;
    std::memcpy(&bits, &loss, sizeof(double));
    return bits;
}

extern "C" uint64_t jit_ai_huber_loss(void* predPtr, void* targetPtr, uint64_t deltaBits) {
    JITExecutionGuard guard;
    if (!predPtr || !targetPtr) return 0;
    JITArray* pred = jitRequireArray(predPtr);
    JITArray* tgt = jitRequireArray(targetPtr);
    int64_t n = std::min(pred->size, tgt->size);
    if (n <= 0) return 0;
    double delta = 1.0;
    if (deltaBits != 0) std::memcpy(&delta, &deltaBits, sizeof(double));
    if (delta <= 0.0) delta = 1.0;
    double sum = 0.0;
    for (int64_t i = 0; i < n; ++i) {
        double diff = std::abs(jit_get_array_num(pred, i) - jit_get_array_num(tgt, i));
        if (diff <= delta) {
            sum += 0.5 * diff * diff;
        } else {
            sum += delta * (diff - 0.5 * delta);
        }
    }
    double loss = sum / static_cast<double>(n);
    uint64_t bits;
    std::memcpy(&bits, &loss, sizeof(double));
    return bits;
}

extern "C" void* jit_ai_layer(const char* typeStr, int64_t inSize, int64_t outSize, uint64_t paramBits) {
    JITExecutionGuard guard;
    void* arrPtr = jit_alloc_array(4);
    JITArray* arr = jitRequireArray(arrPtr);
    arr->data[0] = reinterpret_cast<int64_t>(typeStr ? jit_alloc_string(typeStr) : jit_alloc_string("relu"));
    arr->data[1] = inSize;
    arr->data[2] = outSize;
    arr->data[3] = static_cast<int64_t>(paramBits);
    return arrPtr;
}

extern "C" void* jit_ai_linear(int64_t inSize, int64_t outSize) {
    JITExecutionGuard guard;
    void* arrPtr = jit_alloc_array(3);
    JITArray* arr = jitRequireArray(arrPtr);
    arr->data[0] = reinterpret_cast<int64_t>(jit_alloc_string("linear"));
    arr->data[1] = inSize;
    arr->data[2] = outSize;
    return arrPtr;
}

extern "C" void* jit_ai_dropout(uint64_t paramBits) {
    JITExecutionGuard guard;
    void* arrPtr = jit_alloc_array(2);
    JITArray* arr = jitRequireArray(arrPtr);
    arr->data[0] = reinterpret_cast<int64_t>(jit_alloc_string("dropout"));
    arr->data[1] = static_cast<int64_t>(paramBits);
    return arrPtr;
}

extern "C" void* jit_ai_layer_norm(void* xPtr, void* gammaPtr, void* betaPtr, uint64_t epsBits) {
    JITExecutionGuard guard;
    if (!xPtr) return jit_alloc_typed_array(0, 1);
    JITArray* x = jitRequireArray(xPtr);
    if (x->size == 0) return jit_alloc_typed_array(0, 1);
    JITArray* gamma = gammaPtr ? jitRequireArray(gammaPtr) : nullptr;
    JITArray* beta = betaPtr ? jitRequireArray(betaPtr) : nullptr;
    double eps = 1e-5;
    if (epsBits != 0) std::memcpy(&eps, &epsBits, sizeof(double));
    double sum = 0.0;
    for (int64_t i = 0; i < x->size; ++i) sum += jit_get_array_num(x, i);
    double mean = sum / static_cast<double>(x->size);
    double varSum = 0.0;
    for (int64_t i = 0; i < x->size; ++i) {
        double d = jit_get_array_num(x, i) - mean;
        varSum += d * d;
    }
    double var = varSum / static_cast<double>(x->size);
    double invStd = 1.0 / std::sqrt(var + eps);
    void* resPtr = jit_alloc_typed_array(x->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < x->size; ++i) {
        double g = (gamma && i < gamma->size) ? jit_get_array_num(gamma, i) : 1.0;
        double b = (beta && i < beta->size) ? jit_get_array_num(beta, i) : 0.0;
        double val = g * (jit_get_array_num(x, i) - mean) * invStd + b;
        jit_set_array_float(res, i, val);
    }
    return resPtr;
}

extern "C" void* jit_ai_one_hot(int64_t idx, int64_t numClasses) {
    JITExecutionGuard guard;
    if (numClasses <= 0) return jit_alloc_typed_array(0, 1);
    void* resPtr = jit_alloc_typed_array(numClasses, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < numClasses; ++i) {
        jit_set_array_float(res, i, (i == idx) ? 1.0 : 0.0);
    }
    return resPtr;
}

extern "C" int64_t jit_ai_shape(void* arrPtr) {
    JITExecutionGuard guard;
    if (!arrPtr) return 0;
    JITArray* arr = jitRequireArray(arrPtr);
    if (arr->magic != JIT_ARRAY_MAGIC) return 0;
    return arr->size;
}

extern "C" void* jit_ai_flatten(void* arrPtr) {
    JITExecutionGuard guard;
    if (!arrPtr) return jit_alloc_typed_array(0, 1);
    JITArray* rootArr = jitRequireArray(arrPtr);
    void* resPtr = nullptr;
    {
        std::vector<double> flattened;
        std::function<void(void*)> recurse = [&](void* ptr) {
            if (!ptr) return;
            JITArray* arr = (ptr == arrPtr) ? rootArr : jit_array_from_data_checked(ptr);
            if (!arr) return;
            if (arr->elemType == 5) {
                for (int64_t i = 0; i < arr->size; ++i) {
                    recurse(reinterpret_cast<void*>(jit_array_load_value(arr, i)));
                }
            } else {
                for (int64_t i = 0; i < arr->size; ++i) {
                    flattened.push_back(jit_get_array_num(arr, i));
                }
            }
        };
        recurse(arrPtr);
        resPtr = jit_try_alloc_typed_array(flattened.size(), 1);
        if (resPtr) {
            JITArray* res = jit_array_from_data_checked(resPtr);
            for (size_t i = 0; i < flattened.size(); ++i) {
                jit_set_array_float(res, i, flattened[i]);
            }
        }
    }
    if (!resPtr) jit_raise_runtime_error("Out of memory while allocating array");
    return resPtr;
}

extern "C" int64_t jit_ai_sample_token(void* logitsPtr, uint64_t tempBits) {
    JITExecutionGuard guard;
    if (!logitsPtr) return 0;
    JITArray* arr = jitRequireArray(logitsPtr);
    if (arr->size == 0) return 0;
    double temp = 1.0;
    if (tempBits != 0) std::memcpy(&temp, &tempBits, sizeof(double));
    if (temp < 1e-6) temp = 1e-6;
    double maxVal = jit_get_array_num(arr, 0) / temp;
    for (int64_t i = 1; i < arr->size; ++i) {
        maxVal = std::max(maxVal, jit_get_array_num(arr, i) / temp);
    }
    std::vector<double> probs(arr->size);
    double sum = 0.0;
    for (int64_t i = 0; i < arr->size; ++i) {
        probs[i] = std::exp((jit_get_array_num(arr, i) / temp) - maxVal);
        sum += probs[i];
    }
    for (int64_t i = 0; i < arr->size; ++i) {
        probs[i] = sum > 0.0 ? (probs[i] / sum) : 0.0;
    }
    static std::mt19937 gen(nevaarize::randomSeed());
    std::uniform_real_distribution<double> dis(0.0, 1.0);
    double r = dis(gen);
    double cum = 0.0;
    for (int64_t i = 0; i < arr->size; ++i) {
        cum += probs[i];
        if (r <= cum) return i;
    }
    return arr->size - 1;
}

extern "C" void* jit_ai_embedding(void* tablePtr, int64_t tokenIdx, int64_t embedDim) {
    JITExecutionGuard guard;
    if (!tablePtr || embedDim <= 0) return jit_alloc_typed_array(0, 1);
    JITArray* table = jitRequireArray(tablePtr);
    if (tokenIdx < 0 || embedDim > table->size ||
        tokenIdx > (table->size - embedDim) / embedDim) {
        return jit_alloc_typed_array(0, 1);
    }
    int64_t offset = tokenIdx * embedDim;
    void* resPtr = jit_alloc_typed_array(embedDim, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < embedDim; ++i) {
        jit_set_array_float(res, i, jit_get_array_num(table, offset + i));
    }
    return resPtr;
}

extern "C" void* jit_ai_top_k(void* logitsPtr, int64_t k) {
    JITExecutionGuard guard;
    if (!logitsPtr || k <= 0) return jit_alloc_typed_array(0, 0);
    JITArray* arr = jitRequireArray(logitsPtr);
    if (k > arr->size) k = arr->size;
    void* resPtr = nullptr;
    {
        std::vector<int64_t> indices(arr->size);
        std::iota(indices.begin(), indices.end(), 0);
        std::partial_sort(indices.begin(), indices.begin() + k, indices.end(),
            [&arr](int64_t a, int64_t b) {
                return jit_get_array_num(arr, a) > jit_get_array_num(arr, b);
            });
        resPtr = jit_try_alloc_typed_array(k, 0);
        if (resPtr) {
            JITArray* res = jit_array_from_data_checked(resPtr);
            for (int64_t i = 0; i < k; ++i) {
                res->data[i] = indices[i];
            }
        }
    }
    if (!resPtr) jit_raise_runtime_error("Out of memory while allocating array");
    return resPtr;
}

extern "C" void* jit_ai_xavier_init(int64_t fanIn, int64_t fanOut) {
    JITExecutionGuard guard;
    if (fanIn <= 0 || fanOut <= 0) return jit_alloc_typed_array(0, 1);
    if (fanIn > (1ll << 40) / fanOut) jit_raise_runtime_error("Tensor shape overflows addressable memory");
    int64_t sz = fanIn * fanOut;
    double stddev = std::sqrt(2.0 / static_cast<double>(fanIn + fanOut));
    static std::mt19937 gen(nevaarize::randomSeed());
    std::normal_distribution<double> dis(0.0, stddev);
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < sz; ++i) {
        jit_set_array_float(res, i, dis(gen));
    }
    return resPtr;
}

extern "C" void* jit_ai_he_init(int64_t fanIn, int64_t fanOut) {
    JITExecutionGuard guard;
    if (fanIn <= 0 || fanOut <= 0) return jit_alloc_typed_array(0, 1);
    if (fanIn > (1ll << 40) / fanOut) jit_raise_runtime_error("Tensor shape overflows addressable memory");
    int64_t sz = fanIn * fanOut;
    double stddev = std::sqrt(2.0 / static_cast<double>(fanIn));
    static std::mt19937 gen(nevaarize::randomSeed());
    std::normal_distribution<double> dis(0.0, stddev);
    void* resPtr = jit_alloc_typed_array(sz, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < sz; ++i) {
        jit_set_array_float(res, i, dis(gen));
    }
    return resPtr;
}

extern "C" void* jit_ai_sgd_update(void* wPtr, void* gPtr, uint64_t lrBits) {
    JITExecutionGuard guard;
    if (!wPtr || !gPtr) return jit_alloc_typed_array(0, 1);
    JITArray* w = jitRequireArray(wPtr);
    JITArray* g = jitRequireArray(gPtr);
    int64_t n = std::min(w->size, g->size);
    double lr = 0.001;
    if (lrBits != 0) std::memcpy(&lr, &lrBits, sizeof(double));
    void* resPtr = jit_alloc_typed_array(n, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < n; ++i) {
        jit_set_array_float(res, i, jit_get_array_num(w, i) - lr * jit_get_array_num(g, i));
    }
    return resPtr;
}

extern "C" void* jit_ai_adam_update(void* wPtr, void* gPtr, void* mPtr, void* vPtr,
                                    uint64_t lrBits, uint64_t b1Bits, uint64_t b2Bits,
                                    int64_t t, uint64_t epsBits) {
    JITExecutionGuard guard;
    if (!wPtr || !gPtr || !mPtr || !vPtr) return jit_alloc_typed_array(0, 5);
    JITArray* w = jitRequireArray(wPtr);
    JITArray* g = jitRequireArray(gPtr);
    JITArray* m = jitRequireArray(mPtr);
    JITArray* v = jitRequireArray(vPtr);
    int64_t n = std::min({w->size, g->size, m->size, v->size});
    double lr = 0.001, beta1 = 0.9, beta2 = 0.999, eps = 1e-8;
    if (lrBits != 0) std::memcpy(&lr, &lrBits, sizeof(double));
    if (b1Bits != 0) std::memcpy(&beta1, &b1Bits, sizeof(double));
    if (b2Bits != 0) std::memcpy(&beta2, &b2Bits, sizeof(double));
    if (epsBits != 0) std::memcpy(&eps, &epsBits, sizeof(double));
    if (t < 1) t = 1;
    double beta1_t = std::pow(beta1, static_cast<double>(t));
    double beta2_t = std::pow(beta2, static_cast<double>(t));

    void* newWPtr = jit_alloc_typed_array(n, 1);
    void* newMPtr = jit_alloc_typed_array(n, 1);
    void* newVPtr = jit_alloc_typed_array(n, 1);
    JITArray* newW = jit_array_from_data_checked(newWPtr);
    JITArray* newM = jit_array_from_data_checked(newMPtr);
    JITArray* newV = jit_array_from_data_checked(newVPtr);

    for (int64_t i = 0; i < n; ++i) {
        double grad = jit_get_array_num(g, i);
        double mVal = beta1 * jit_get_array_num(m, i) + (1.0 - beta1) * grad;
        double vVal = beta2 * jit_get_array_num(v, i) + (1.0 - beta2) * grad * grad;
        double mHat = mVal / (1.0 - beta1_t);
        double vHat = vVal / (1.0 - beta2_t);
        double wVal = jit_get_array_num(w, i) - lr * mHat / (std::sqrt(vHat) + eps);
        jit_set_array_float(newM, i, mVal);
        jit_set_array_float(newV, i, vVal);
        jit_set_array_float(newW, i, wVal);
    }
    void* resPtr = jit_alloc_typed_array(3, 5);
    JITArray* res = jit_array_from_data_checked(resPtr);
    res->data[0] = reinterpret_cast<int64_t>(newWPtr);
    res->data[1] = reinterpret_cast<int64_t>(newMPtr);
    res->data[2] = reinterpret_cast<int64_t>(newVPtr);
    return resPtr;
}

extern "C" void* jit_ai_clip_grad_norm(void* gPtr, uint64_t maxNormBits) {
    JITExecutionGuard guard;
    if (!gPtr) return jit_alloc_typed_array(0, 1);
    JITArray* g = jitRequireArray(gPtr);
    double maxNorm = 1.0;
    if (maxNormBits != 0) std::memcpy(&maxNorm, &maxNormBits, sizeof(double));
    double sum = 0.0;
    for (int64_t i = 0; i < g->size; ++i) {
        double v = jit_get_array_num(g, i);
        sum += v * v;
    }
    double norm = std::sqrt(sum);
    double scale = (norm > maxNorm && norm > 0.0) ? (maxNorm / norm) : 1.0;
    void* resPtr = jit_alloc_typed_array(g->size, 1);
    JITArray* res = jit_array_from_data_checked(resPtr);
    for (int64_t i = 0; i < g->size; ++i) {
        jit_set_array_float(res, i, jit_get_array_num(g, i) * scale);
    }
    return resPtr;
}

// --- HTTP Module Bridges ---
static std::mutex g_httpRegistryMutex;
static int64_t g_nextHttpServerId = 1;
static int64_t g_defaultHttpServerId = 0;
static std::unordered_map<int64_t, std::shared_ptr<nevaarize::HTTPServer>> g_httpServers;
std::atomic<bool> g_httpRegistryUsed{false};

static std::mutex g_jitFunctionMaskMutex;
static std::unordered_map<uint64_t, uint8_t> g_jitFunctionRequestMasks;

void jit_register_function_request_mask(uint64_t address, uint8_t mask) {
    std::lock_guard<std::mutex> lock(g_jitFunctionMaskMutex);
    g_jitFunctionRequestMasks[address] = mask;
}

bool jit_lookup_function_request_mask(uint64_t address, uint8_t& mask) {
    std::lock_guard<std::mutex> lock(g_jitFunctionMaskMutex);
    auto it = g_jitFunctionRequestMasks.find(address);
    if (it == g_jitFunctionRequestMasks.end()) return false;
    mask = it->second;
    return true;
}

static std::unordered_map<uint64_t, std::string> g_jitFunctionConstantReturns;

void jit_register_function_constant_return(uint64_t address, const std::string& value) {
    std::lock_guard<std::mutex> lock(g_jitFunctionMaskMutex);
    g_jitFunctionConstantReturns[address] = value;
}

bool jit_lookup_function_constant_return(uint64_t address, std::string& value) {
    std::lock_guard<std::mutex> lock(g_jitFunctionMaskMutex);
    auto it = g_jitFunctionConstantReturns.find(address);
    if (it == g_jitFunctionConstantReturns.end()) return false;
    value = it->second;
    return true;
}

