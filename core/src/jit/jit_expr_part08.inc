                        if (moduleName == "ai") {
                            jit_csv_source_dir = sourceDir;
                            if (memberName == "Zeros" || memberName == "zeros") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_zeros), slots, 5);
                            }
                            if (memberName == "Ones" || memberName == "ones") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_ones), slots, 5);
                            }
                            if (memberName == "Full" || memberName == "full") {
                                auto slots = evalArgsToSlots(node.children);
                                if (slots.size() == 2) {
                                    int32_t valSlot = slots[1];
                                    slots[1] = allocateStackSlot();
                                    CodeBuffer& b = codegen.getCode();
                                    b.emit8(0x48); b.emit8(0xC7); b.emit8(0x85);
                                    b.emit32(static_cast<uint32_t>(slots[1]));
                                    b.emit32(0);
                                    slots.push_back(valSlot);
                                }
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_full), slots, 5);
                            }
                            if (memberName == "RandN" || memberName == "randn") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_randn), slots, 5);
                            }
                            if (memberName == "RandU" || memberName == "randu") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_randu), slots, 5);
                            }
                            if (memberName == "Add" || memberName == "add") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_add), slots, 5);
                            }
                            if (memberName == "Sub" || memberName == "sub") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sub), slots, 5);
                            }
                            if (memberName == "Mul" || memberName == "mul") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_mul), slots, 5);
                            }
                            if (memberName == "Div" || memberName == "div") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_div), slots, 5);
                            }
                            if (memberName == "Scale" || memberName == "scale") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_scale), slots, 5);
                            }
                            if (memberName == "Sum" || memberName == "sum") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sum), slots, 1);
                            }
                            if (memberName == "Mean" || memberName == "mean") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_mean), slots, 1);
                            }
                            if (memberName == "Max" || memberName == "max") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_max), slots, 1);
                            }
                            if (memberName == "Min" || memberName == "min") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_min), slots, 1);
                            }
                            if (memberName == "Argmax" || memberName == "argmax") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_argmax), slots, 0);
                            }
                            if (memberName == "Argmin" || memberName == "argmin") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_argmin), slots, 0);
                            }
                            if (memberName == "Dot" || memberName == "dot") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_dot), slots, 1);
                            }
                            if (memberName == "MatMul" || memberName == "matMul" || memberName == "matmul") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 5) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_matmul), slots, 5);
                            }
                            if (memberName == "Transpose" || memberName == "transpose") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_transpose), slots, 5);
                            }
                            if (memberName == "ReLU" || memberName == "relu") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_relu), slots, 5);
                            }
                            if (memberName == "Sigmoid" || memberName == "sigmoid") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sigmoid), slots, 5);
                            }
                            if (memberName == "Tanh" || memberName == "tanh") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_tanh), slots, 5);
                            }
                            if (memberName == "Softmax" || memberName == "softmax") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_softmax), slots, 5);
                            }
                            if (memberName == "Sequential" || memberName == "sequential") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sequential), slots, 0);
                            }
                            if (memberName == "train" || memberName == "Train") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 4) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_train), slots, 1);
                            }
                            if (memberName == "predict" || memberName == "Predict") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_predict), slots, 5);
                            }
                            if (memberName == "loadModel" || memberName == "LoadModel") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_load_model), slots, 0);
                            }
                            if (memberName == "saveModel" || memberName == "SaveModel") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_save_model), slots, 0);
                            }
                            if (memberName == "getModelInfo" || memberName == "GetModelInfo") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_get_model_info), slots, 5);
                            }
                            if (memberName == "LeakyReLU" || memberName == "leakyrelu" || memberName == "leakyReLU") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_leaky_relu), slots, 5);
                            }
                            if (memberName == "GELU" || memberName == "gelu") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_gelu), slots, 5);
                            }
                            if (memberName == "SiLU" || memberName == "silu") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_silu), slots, 5);
                            }
                            if (memberName == "Layer" || memberName == "layer") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 4) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_layer), slots, 5);
                            }
                            if (memberName == "Linear" || memberName == "linear") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_linear), slots, 5);
                            }
                            if (memberName == "Dropout" || memberName == "dropout") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_dropout), slots, 5);
                            }
                            if (memberName == "LayerNorm" || memberName == "layerNorm" || memberName == "layernorm") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 4) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_layer_norm), slots, 5);
                            }
                            if (memberName == "MSELoss" || memberName == "mseLoss" || memberName == "mseloss" || memberName == "mse") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_mse_loss), slots, 1);
                            }
                            if (memberName == "L1Loss" || memberName == "l1Loss" || memberName == "l1loss" || memberName == "l1") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_l1_loss), slots, 1);
                            }
                            if (memberName == "BCELoss" || memberName == "bceLoss" || memberName == "bceloss" || memberName == "bce") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_bce_loss), slots, 1);
                            }
                            if (memberName == "CrossEntropyLoss" || memberName == "crossEntropyLoss" || memberName == "crossentropy") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_cross_entropy_loss), slots, 1);
                            }
                            if (memberName == "HuberLoss" || memberName == "huberLoss" || memberName == "huberloss") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_huber_loss), slots, 1);
                            }
                            if (memberName == "OneHot" || memberName == "oneHot") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_one_hot), slots, 5);
                            }
                            if (memberName == "Shape" || memberName == "shape") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_shape), slots, 0);
                            }
                            if (memberName == "Flatten" || memberName == "flatten") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_flatten), slots, 5);
                            }
                            if (memberName == "SampleToken" || memberName == "sampleToken") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sample_token), slots, 0);
                            }
                            if (memberName == "Embedding" || memberName == "embedding") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_embedding), slots, 5);
                            }
                            if (memberName == "TopK" || memberName == "topK") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_top_k), slots, 5);
                            }
                            if (memberName == "XavierInit" || memberName == "xavierInit") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_xavier_init), slots, 5);
                            }
                            if (memberName == "HeInit" || memberName == "heInit") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_he_init), slots, 5);
                            }
                            if (memberName == "SGDUpdate" || memberName == "sgdUpdate") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_sgd_update), slots, 5);
                            }
                            if (memberName == "AdamUpdate" || memberName == "adamUpdate") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 9) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_adam_update), slots, 5);
                            }
                            if (memberName == "ClipGradNorm" || memberName == "clipGradNorm") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_clip_grad_norm), slots, 5);
                            }
                            if (memberName == "numLayers" || memberName == "NumLayers") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_model_num_layers), slots, 0);
                            }
                        }

                        if (moduleName == "http") {
                            if (memberName == "Server" || memberName == "server") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_server_create), slots, 0);
                            }
                            if (memberName == "Response" || memberName == "response") {
                                std::vector<NodeIndex> statusArgs;
                                if (!node.children.empty()) statusArgs.push_back(node.children[0]);
                                auto slots = evalArgsToSlots(statusArgs);
                                while (slots.size() < 1) padSlotZero(slots);
                                if (node.children.size() > 1) {
                                    auto headerSlot = evalArgsToSlots({node.children[1]});
                                    slots.push_back(headerSlot.empty() ? 0 : headerSlot[0]);
                                } else {
                                    padSlotZero(slots);
                                }
                                std::vector<NodeIndex> bodyArgs;
                                if (node.children.size() > 2) bodyArgs.push_back(node.children[2]);
                                auto typedBody = evalTypedArgsToSlots(bodyArgs, 1);
                                slots.insert(slots.end(), typedBody.begin(), typedBody.end());
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_response), slots, 6);
                            }
                            if (memberName == "Request" || memberName == "request") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 5) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_request), slots, 6);
                            }
                            if (memberName == "Stats" || memberName == "stats") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_server_stats), slots, 6);
                            }
                            if (memberName == "get" || memberName == "Get") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_get), slots, 6);
                            }
                            if (memberName == "post" || memberName == "Post") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_post), slots, 6);
                            }
                            if (memberName == "parse" || memberName == "Parse") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_parse), slots, 6);
                            }
                            if (memberName == "stringify" || memberName == "Stringify") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_stringify), slots, 4);
                            }
                            if (memberName == "route" || memberName == "Route") {
                                if (node.children.size() >= 4) {
                                    std::vector<int32_t> prefix = evalArgsToSlots(
                                        {node.children[0], node.children[1], node.children[2]});
                                    auto handler = evalTypedArgsToSlots({node.children[3]}, 1);
                                    prefix.insert(prefix.end(), handler.begin(), handler.end());
                                    return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_server_route), prefix, 0);
                                }
                                if (node.children.size() < 3) {
                                    throw std::runtime_error("http.route requires (method, path, handler) or (server, method, path, handler)");
                                }
                                std::vector<int32_t> prefix = evalArgsToSlots({node.children[0], node.children[1]});
                                auto handler = evalTypedArgsToSlots({node.children[2]}, 1);
                                prefix.insert(prefix.end(), handler.begin(), handler.end());
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_route), prefix, 0);
                            }
                            if (memberName == "Listen" || memberName == "listen") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_server_listen), slots, 0);
                            }
                            if (memberName == "ListenAsync" || memberName == "listenAsync") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_server_listen_async), slots, 0);
                            }
                            if (memberName == "Port" || memberName == "port") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_server_port), slots, 0);
                            }
                            if (memberName == "Stop" || memberName == "stop") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_server_stop), slots, 0);
                            }
                            if (memberName == "serve" || memberName == "Serve") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_serve), slots, 0);
                            }
                            if (memberName == "UnixServer" || memberName == "unixServer") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_unix_server), slots, 0);
                            }
                            if (memberName == "Use" || memberName == "use") {
                                if (node.children.size() < 2) {
                                    throw std::runtime_error("http.Use requires (server, handler)");
                                }
                                std::vector<int32_t> prefix = evalArgsToSlots({node.children[0]});
                                auto handler = evalTypedArgsToSlots({node.children[1]}, 1);
                                prefix.insert(prefix.end(), handler.begin(), handler.end());
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_use), prefix, 0);
                            }
                            if (memberName == "Next" || memberName == "next") {
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_next), {}, 0);
                            }
                            if (memberName == "StreamStart" || memberName == "streamStart") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_stream_start), slots, 0);
                            }
                            if (memberName == "StreamWrite" || memberName == "streamWrite") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_stream_write), slots, 0);
                            }
                            if (memberName == "StreamEvent" || memberName == "streamEvent") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 4) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_stream_event), slots, 0);
                            }
                            if (memberName == "StreamEnd" || memberName == "streamEnd") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_stream_end), slots, 0);
                            }
                            if (memberName == "CookieParse" || memberName == "cookieParse") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_cookie_parse), slots, 6);
                            }
                            if (memberName == "CookieSerialize" || memberName == "cookieSerialize") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_cookie_serialize), slots, 4);
                            }
                            if (memberName == "ParseMultipart" || memberName == "parseMultipart") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_parse_multipart), slots, 5);
                            }
                            if (memberName == "TlsConnect" || memberName == "tlsConnect") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 5) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_tls_connect), slots, 0);
                            }
                            if (memberName == "TlsListen" || memberName == "tlsListen") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 5) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_tls_listen), slots, 0);
                            }
                            if (memberName == "TlsAccept" || memberName == "tlsAccept") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_tls_accept), slots, 0);
                            }
                            if (memberName == "TlsRead" || memberName == "tlsRead") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_tls_read), slots, 4);
                            }
                            if (memberName == "TlsWrite" || memberName == "tlsWrite") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_tls_write), slots, 0);
                            }
                            if (memberName == "TlsClose" || memberName == "tlsClose") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_tls_close), slots, 0);
                            }
                            if (memberName == "TlsAlpn" || memberName == "tlsAlpn") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_tls_alpn), slots, 4);
                            }
                            if (memberName == "TlsLastError" || memberName == "tlsLastError") {
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_tls_last_error), {}, 4);
                            }
                            if (memberName == "H2Get" || memberName == "h2Get") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 3) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_h2_get), slots, 4);
                            }
                            if (memberName == "H2Serve" || memberName == "h2Serve") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 6) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_h2_serve), slots, 0);
                            }
                            if (memberName == "H2LastError" || memberName == "h2LastError") {
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_h2_last_error), {}, 4);
                            }
                        }

                        if (moduleName == "websocket") {
                            std::string lowerName = memberName;
                            std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                                           [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                            auto dispatch = [&](uint64_t fnPtr, int requiredArgs, int64_t retType) -> JITValue {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < static_cast<size_t>(requiredArgs)) padSlotZero(slots);
                                if (slots.size() > static_cast<size_t>(requiredArgs)) {
                                    slots.resize(static_cast<size_t>(requiredArgs));
                                }
                                return emitNativeCall(fnPtr, slots, retType);
                            };
                            if (lowerName == "client" || lowerName == "connect") return dispatch(reinterpret_cast<uint64_t>(jit_http_ws_client), 4, 0);
                            if (lowerName == "listen") return dispatch(reinterpret_cast<uint64_t>(jit_http_ws_listen), 3, 0);
                            if (lowerName == "accept") return dispatch(reinterpret_cast<uint64_t>(jit_http_ws_accept), 1, 0);
                            if (lowerName == "send") return dispatch(reinterpret_cast<uint64_t>(jit_http_ws_send), 2, 0);
                            if (lowerName == "sendbinary") return dispatch(reinterpret_cast<uint64_t>(jit_http_ws_send_binary), 2, 0);
                            if (lowerName == "recv") return dispatch(reinterpret_cast<uint64_t>(jit_http_ws_recv), 2, 4);
                            if (lowerName == "ping") return dispatch(reinterpret_cast<uint64_t>(jit_http_ws_ping), 2, 0);
                            if (lowerName == "close") return dispatch(reinterpret_cast<uint64_t>(jit_http_ws_close), 3, 0);
                            if (lowerName == "closehandle") return dispatch(reinterpret_cast<uint64_t>(jit_http_ws_close_handle), 1, 0);
                            if (lowerName == "lastopcode") return dispatch(reinterpret_cast<uint64_t>(jit_http_ws_last_opcode), 1, 0);
                            if (lowerName == "lasterror") return emitNativeCall(reinterpret_cast<uint64_t>(jit_http_ws_last_error), {}, 4);
                            throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'websocket'");
                        }

                        if (moduleName == "edit") {
                            std::string lowerName = memberName;
                            std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                                           [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                            auto dispatch = [&](uint64_t fnPtr, int requiredArgs, int64_t retType) -> JITValue {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < static_cast<size_t>(requiredArgs)) padSlotZero(slots);
                                if (slots.size() > static_cast<size_t>(requiredArgs)) {
                                    slots.resize(static_cast<size_t>(requiredArgs));
                                }
                                return emitNativeCall(fnPtr, slots, retType);
                            };
                            if (lowerName == "replaceexact") return dispatch(reinterpret_cast<uint64_t>(jit_edit_replace_exact), 3, 6);
                            if (lowerName == "replaceunique") return dispatch(reinterpret_cast<uint64_t>(jit_edit_replace_unique), 3, 6);
                            if (lowerName == "replacefirst") return dispatch(reinterpret_cast<uint64_t>(jit_edit_replace_first), 3, 6);
                            if (lowerName == "replacelast") return dispatch(reinterpret_cast<uint64_t>(jit_edit_replace_last), 3, 6);
                            if (lowerName == "replacenth") return dispatch(reinterpret_cast<uint64_t>(jit_edit_replace_nth), 4, 6);
                            if (lowerName == "replaceinrange") return dispatch(reinterpret_cast<uint64_t>(jit_edit_replace_in_range), 5, 6);
                            if (lowerName == "replacebatch") return dispatch(reinterpret_cast<uint64_t>(jit_edit_replace_batch), 3, 6);
                            if (lowerName == "previewreplace") return dispatch(reinterpret_cast<uint64_t>(jit_edit_preview_replace), 3, 6);
                            if (lowerName == "replaceregex") return dispatch(reinterpret_cast<uint64_t>(jit_edit_replace_regex), 3, 6);
                            if (lowerName == "replacerange") return dispatch(reinterpret_cast<uint64_t>(jit_edit_replace_range), 4, 6);
                            if (lowerName == "insertlines") return dispatch(reinterpret_cast<uint64_t>(jit_edit_insert_lines), 3, 6);
                            if (lowerName == "deleterange") return dispatch(reinterpret_cast<uint64_t>(jit_edit_delete_range), 3, 6);
                            if (lowerName == "countlines") return dispatch(reinterpret_cast<uint64_t>(jit_edit_count_lines), 1, 0);
                            if (lowerName == "findlines") return dispatch(reinterpret_cast<uint64_t>(jit_edit_find_lines), 2, 5);
                            if (lowerName == "findregexlines") return dispatch(reinterpret_cast<uint64_t>(jit_edit_find_regex_lines), 2, 5);
                            if (lowerName == "readlines") return dispatch(reinterpret_cast<uint64_t>(jit_edit_read_lines), 3, 4);
                            if (lowerName == "difftext") return dispatch(reinterpret_cast<uint64_t>(jit_edit_diff_text), 3, 4);
                            if (lowerName == "difffile") return dispatch(reinterpret_cast<uint64_t>(jit_edit_diff_file), 2, 4);
                            throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'edit'");
                        }

                        if (moduleName == "codegen") {
                            std::string lowerName = memberName;
                            std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                                           [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                            auto dispatch = [&](uint64_t fnPtr, int requiredArgs, int64_t retType) -> JITValue {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < static_cast<size_t>(requiredArgs)) padSlotZero(slots);
                                if (slots.size() > static_cast<size_t>(requiredArgs)) {
                                    slots.resize(static_cast<size_t>(requiredArgs));
                                }
                                return emitNativeCall(fnPtr, slots, retType);
                            };
                            if (lowerName == "languages") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_languages), 0, 5);
                            if (lowerName == "haslanguage") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_has_language), 1, 0);
                            if (lowerName == "presets") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_presets), 0, 5);
                            if (lowerName == "module") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_module), 2, 4);
                            if (lowerName == "class") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_class), 2, 4);
                            if (lowerName == "fn") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_fn), 2, 4);
                            if (lowerName == "ifelse") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_if_else), 2, 4);
                            if (lowerName == "match") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_match), 2, 4);
                            if (lowerName == "loop") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_loop), 2, 4);
                            if (lowerName == "trycatch") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_try_catch), 2, 4);
                            if (lowerName == "html") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_html), 1, 4);
                            if (lowerName == "css") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_css), 1, 4);
                            if (lowerName == "project") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_project), 2, 6);
                            if (lowerName == "tree") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_tree), 3, 6);
                            if (lowerName == "remove") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_remove), 3, 6);
                            if (lowerName == "ephemeral") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_ephemeral), 4, 6);
                            if (lowerName == "sweep") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_sweep), 3, 6);
                            if (lowerName == "plan") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_plan), 3, 6);
                            if (lowerName == "rollback") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_rollback), 3, 6);
                            if (lowerName == "inject") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_inject), 3, 6);
                            if (lowerName == "crud") return dispatch(reinterpret_cast<uint64_t>(jit_codegen_crud), 4, 6);
                            throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'codegen'");
                        }

                        if (moduleName == "regex") {
                            std::string lowerName = memberName;
                            std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                                           [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                            auto dispatch = [&](uint64_t fnPtr, int requiredArgs, int64_t retType) -> JITValue {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < static_cast<size_t>(requiredArgs)) padSlotZero(slots);
                                if (slots.size() > static_cast<size_t>(requiredArgs)) {
                                    slots.resize(static_cast<size_t>(requiredArgs));
                                }
                                return emitNativeCall(fnPtr, slots, retType);
                            };
                            if (lowerName == "isvalid") return dispatch(reinterpret_cast<uint64_t>(jit_regex_is_valid), 1, 0);
                            if (lowerName == "ismatch") return dispatch(reinterpret_cast<uint64_t>(jit_regex_is_match), 2, 0);
                            if (lowerName == "fullmatch") return dispatch(reinterpret_cast<uint64_t>(jit_regex_full_match), 2, 0);
                            if (lowerName == "find") return dispatch(reinterpret_cast<uint64_t>(jit_regex_find), 2, 4);
                            if (lowerName == "findall") return dispatch(reinterpret_cast<uint64_t>(jit_regex_find_all), 2, 5);
                            if (lowerName == "split") return dispatch(reinterpret_cast<uint64_t>(jit_regex_split), 2, 5);
                            if (lowerName == "replaceall") return dispatch(reinterpret_cast<uint64_t>(jit_regex_replace_all), 3, 4);
                            throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module 'regex'");
                        }

                        if (moduleName == "simd") {
                            if (memberName == "detect" || memberName == "Detect") {
                                auto slots = evalArgsToSlots(node.children);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_detect), slots, 4); // string
                            }
                            if (memberName == "level" || memberName == "Level") {
                                auto slots = evalArgsToSlots(node.children);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_level), slots, 0); // int
                            }
                            if (memberName == "add" || memberName == "Add" || memberName == "VectorAdd") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_add), slots, 5); // array
                            }
                            if (memberName == "sub" || memberName == "Sub" || memberName == "VectorSub") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_sub), slots, 5); // array
                            }
                            if (memberName == "mul" || memberName == "Mul" || memberName == "VectorMul") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_mul), slots, 5); // array
                            }
                            if (memberName == "dot" || memberName == "Dot" || memberName == "VectorDot") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_dot), slots, 1); // float
                            }
                            if (memberName == "sum" || memberName == "Sum" || memberName == "VectorSum") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_sum), slots, 1); // float
                            }
                            if (memberName == "min" || memberName == "Min") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_min), slots, 1); // float
                            }
                            if (memberName == "max" || memberName == "Max") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_ai_max), slots, 1); // float
                            }
                            if (memberName == "scale" || memberName == "Scale" || memberName == "VectorScale") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 2) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_scale), slots, 5); // array
                            }
                            if (memberName == "sumLoop" || memberName == "SumLoop") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_simd_sum_loop), slots, 0); // int
                            }
                        }

                        if (moduleName == "task") {
                            if (memberName == "spawn" || memberName == "Spawn") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_async_spawn), slots, 10); // ASYNC_HANDLE
                            }
                            if (memberName == "await" || memberName == "Await") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_await_task), slots, -1);
                            }
                            if (memberName == "status" || memberName == "Status") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_task_status), slots, 4); // string
                            }
                            if (memberName == "isTask" || memberName == "IsTask") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_is_task), slots, 0); // int
                            }
                            if (memberName == "free" || memberName == "Free") {
                                auto slots = evalArgsToSlots(node.children);
                                while (slots.size() < 1) padSlotZero(slots);
                                return emitNativeCall(reinterpret_cast<uint64_t>(jit_task_free), slots, 0);
                            }
                        }

                        if (!variables.count(aliasNode.name)) {
                            throw std::runtime_error("Unknown stdlib method '" + memberName + "' on module '" + moduleName + "'");
                        }
                    }
                }
                
                // Specialized inline path for simple integer array pushes:
                // arr.push(i) where arr is a local variable and i is a statically-int local/literal.
                if (memberName == "push" && callee.left != INVALID_NODE && !node.children.empty()) {
                    const ASTNode& recvNode = ast.get(callee.left);
                    const ASTNode& argNode = ast.get(node.children[0]);
                    bool recvOk = recvNode.type == NodeType::IDENTIFIER && variables.count(recvNode.name) &&
                                  !variables[recvNode.name].isXMMRegister;
                    bool argSymbol = argNode.type == NodeType::IDENTIFIER && knownIntVars.count(argNode.name) > 0 &&
                                     variables.count(argNode.name) && !variables[argNode.name].isXMMRegister;
                    bool argLiteral = argNode.type == NodeType::LITERAL_INT;
                    if (recvOk && (argSymbol || argLiteral)) {
                        VarLocation recvLoc = variables[recvNode.name];
                        VarLocation argLoc{};
                        bool argInReg = false;
                        bool argFromStack = false;
                        int64_t argImm = 0;
                        X64Reg argValReg = X64Reg::R8;
                        if (argSymbol) {
                            argLoc = variables[argNode.name];
                            if (argLoc.isRegister) {
                                argInReg = true;
                                argValReg = argLoc.reg;
                            } else {
                                argFromStack = true;
                            }
                        } else {
                            argImm = std::get<int64_t>(argNode.literal.data);
                        }

                        int32_t retSlot = allocateStackSlot();
                        int32_t rspSaveSlot = allocateStackSlot();
                        const X64Reg scratchOrder[] = {
                            X64Reg::RAX, X64Reg::RCX, X64Reg::RDX, X64Reg::RSI, X64Reg::RDI,
                            X64Reg::R8, X64Reg::R9, X64Reg::R10, X64Reg::R11
                        };
                        std::vector<X64Reg> savedScratch;
                        for (X64Reg r : scratchOrder) {
                            if (regInUse[static_cast<int>(r)]) {
                                bool hi = static_cast<uint8_t>(r) >= 8;
                                if (hi) buf.emit8(0x41);
                                buf.emit8(0x50 + (static_cast<uint8_t>(r) & 0x7));
                                savedScratch.push_back(r);
                            }
                        }
                        auto emitStoreIndexed = [&](X64Reg base, X64Reg index, X64Reg src) {
                            bool sh = static_cast<uint8_t>(src) >= 8;
                            buf.emit8(0x48 | (sh ? 0x04 : 0));
                            buf.emit8(0x89);
                            buf.emit8(0x04 | ((static_cast<uint8_t>(src) & 0x7) << 3));
                            buf.emit8(0xCF); // SIB: scale 8, index=rcx, base=rdi
                            (void)base; (void)index;
                        };

                        // Fast path
                        if (recvLoc.isRegister) {
                            emitMovRegReg(X64Reg::RDI, recvLoc.reg);
                        } else {
                            emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, recvLoc.stackOffset);
                        }
                        // Verify receiver is an array via its dynamic type slot.
                        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xBD);
                        buf.emit32(static_cast<uint32_t>(recvLoc.stackOffset + 8));
                        buf.emit8(5);
                        buf.emit8(0x0F); buf.emit8(0x85);
                        size_t typeSlowPatch = buf.getOffset(); buf.emit32(0);

                        emitLoadDisp32(buf, X64Reg::RCX, X64Reg::RDI, -8);
                        buf.emit8(0x48); buf.emit8(0x85); buf.emit8(0xC9); // test rcx, rcx
                        buf.emit8(0x0F); buf.emit8(0x88); // js slow (forwarded alias)
                        size_t sizeSlowPatch = buf.getOffset(); buf.emit32(0);
                        emitLoadDisp32(buf, X64Reg::RDX, X64Reg::RDI, -16);
                        buf.emit8(0x48); buf.emit8(0x39); buf.emit8(0xD1); // cmp rcx, rdx
                        buf.emit8(0x0F); buf.emit8(0x8D); // jge slow
                        size_t capSlowPatch = buf.getOffset(); buf.emit32(0);

                        // Element type must match int (0) for the fast path.
                        buf.emit8(0x83); buf.emit8(0x7F); buf.emit8(0xEC); buf.emit8(0);
                        buf.emit8(0x0F); buf.emit8(0x85);
                        size_t elemSlowPatch = buf.getOffset(); buf.emit32(0);

                        if (argFromStack) {
                            emitLoadDisp32(buf, X64Reg::R8, X64Reg::RBP, argLoc.stackOffset);
                        } else if (!argInReg) {
                            emitMovImm64(buf, X64Reg::R8, static_cast<uint64_t>(argImm));
                        }
                        emitStoreIndexed(X64Reg::RDI, X64Reg::RCX, argValReg);
                        buf.emit8(0x48); buf.emit8(0xFF); buf.emit8(0xC1); // inc rcx
                        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0x4F); buf.emit8(0xF8); // mov [rdi-8], rcx
                        emitStoreDisp32(buf, X64Reg::RBP, retSlot, X64Reg::RDI);
                        buf.emit8(0xE9);
                        size_t fastDonePatch = buf.getOffset(); buf.emit32(0);

                        size_t slowStart = buf.getOffset();
                        buf.patch32(typeSlowPatch, static_cast<uint32_t>(slowStart - (typeSlowPatch + 4)));
                        buf.patch32(capSlowPatch, static_cast<uint32_t>(slowStart - (capSlowPatch + 4)));
                        buf.patch32(elemSlowPatch, static_cast<uint32_t>(slowStart - (elemSlowPatch + 4)));
                        buf.patch32(sizeSlowPatch, static_cast<uint32_t>(slowStart - (sizeSlowPatch + 4)));

                        // Slow path: runtime growth / type transition / non-array behavior.
                        emitActivePinnedSync();
                        buf.emit8(0x48); buf.emit8(0x89); buf.emit8(0xA5);
                        buf.emit32(static_cast<uint32_t>(rspSaveSlot)); // mov [rbp+slot], rsp
                        buf.emit8(0x48); buf.emit8(0x83); buf.emit8(0xE4); buf.emit8(0xF0); // and rsp, -16
                        if (recvLoc.isRegister) {
                            emitMovRegReg(X64Reg::RDI, recvLoc.reg);
                        } else {
                            emitLoadDisp32(buf, X64Reg::RDI, X64Reg::RBP, recvLoc.stackOffset);
                        }
                        if (argInReg) {
                            emitMovRegReg(X64Reg::RSI, argLoc.reg);
                        } else if (argFromStack) {
                            emitLoadDisp32(buf, X64Reg::RSI, X64Reg::RBP, argLoc.stackOffset);
                        } else {
                            emitMovImm64(buf, X64Reg::RSI, static_cast<uint64_t>(argImm));
                        }
                        buf.emit8(0x48); buf.emit8(0x31); buf.emit8(0xD2); // xor rdx, rdx
                        emitCallAddress(buf, reinterpret_cast<uint64_t>(jit_array_push_typed));
                        emitLoadDisp32(buf, X64Reg::RSP, X64Reg::RBP, rspSaveSlot);
                        emitStoreDisp32(buf, X64Reg::RBP, retSlot, X64Reg::RAX);
                        if (recvLoc.isRegister) {
                            emitMovRegReg(recvLoc.reg, X64Reg::RAX);
                        } else {
                            emitStoreDisp32(buf, X64Reg::RBP, recvLoc.stackOffset, X64Reg::RAX);
                        }

                        size_t donePos = buf.getOffset();
                        buf.patch32(fastDonePatch, static_cast<uint32_t>(donePos - (fastDonePatch + 4)));

                        for (auto it = savedScratch.rbegin(); it != savedScratch.rend(); ++it) {
                            X64Reg r = *it;
                            bool hi = static_cast<uint8_t>(r) >= 8;
                            if (hi) buf.emit8(0x41);
                            buf.emit8(0x58 + (static_cast<uint8_t>(r) & 0x7));
                        }

                        X64Reg dst = allocateReg();
                        emitLoadDisp32(buf, dst, X64Reg::RBP, retSlot);
                        JITValue result;
                        result.valueReg = dst;
                        result.typeReg = allocateReg();
                        emitMovImm64(buf, result.typeReg, 5);
                        return result;
                    }
                }

                // Module function calls like ai.loadModel()
                // Compile the object first
                JITValue objVal = compileExpr(ast, callee.left);
                X64Reg objReg = objVal.valueReg;

                // Instance string methods share the exact native implementations
                // used by namespace calls (str.toUpperCase(), str.split(...), ...).
                std::string lowerMember = memberName;
                std::transform(lowerMember.begin(), lowerMember.end(), lowerMember.begin(),
                               [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
                {
                    uint64_t stringFn = 0;
                    int64_t stringRet = 4;
                    int requiredAfterObject = -1;
                    if (lowerMember == "touppercase") { stringFn = reinterpret_cast<uint64_t>(jit_string_to_upper); requiredAfterObject = 0; }
                    else if (lowerMember == "tolowercase") { stringFn = reinterpret_cast<uint64_t>(jit_string_to_lower); requiredAfterObject = 0; }
                    else if (lowerMember == "trim") { stringFn = reinterpret_cast<uint64_t>(jit_string_trim); requiredAfterObject = 0; }
                    else if (lowerMember == "split") { stringFn = reinterpret_cast<uint64_t>(jit_string_split); stringRet = 5; requiredAfterObject = 1; }
                    else if (lowerMember == "replace") { stringFn = reinterpret_cast<uint64_t>(jit_string_replace); requiredAfterObject = 2; }
                    else if (lowerMember == "replacefirst") { stringFn = reinterpret_cast<uint64_t>(jit_string_replace_first); requiredAfterObject = 2; }
                    else if (lowerMember == "replacelast") { stringFn = reinterpret_cast<uint64_t>(jit_string_replace_last); requiredAfterObject = 2; }
                    else if (lowerMember == "substring") { stringFn = reinterpret_cast<uint64_t>(jit_string_substring); requiredAfterObject = 2; }
                    else if (lowerMember == "charat") { stringFn = reinterpret_cast<uint64_t>(jit_string_char_at); requiredAfterObject = 1; }
                    else if (lowerMember == "charcodeat") { stringFn = reinterpret_cast<uint64_t>(jit_string_char_code_at); stringRet = 0; requiredAfterObject = 1; }
                    if (lowerMember == "contains" && !node.children.empty()) {
                        int32_t objSlot = allocateStackSlot();
                        int32_t objTypeSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                        emitStoreDisp32(buf, X64Reg::RBP, objTypeSlot, objVal.typeReg);
                        freeReg(objVal.valueReg);
                        freeReg(objVal.typeReg);
                        JITValue arg = compileExpr(ast, node.children[0]);
                        int32_t argSlot = allocateStackSlot();
                        int32_t argTypeSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, argSlot, arg.valueReg);
                        emitStoreDisp32(buf, X64Reg::RBP, argTypeSlot, arg.typeReg);
                        freeReg(arg.valueReg);
                        freeReg(arg.typeReg);
                        return emitNativeCall(reinterpret_cast<uint64_t>(jit_contains_any),
                                              {objSlot, objTypeSlot, argSlot, argTypeSlot}, 0);
                    }
                    else if (lowerMember == "contains") { stringFn = reinterpret_cast<uint64_t>(jit_string_contains); stringRet = 0; requiredAfterObject = 1; }
                    else if (lowerMember == "indexof") { stringFn = reinterpret_cast<uint64_t>(jit_string_index_of); stringRet = 0; requiredAfterObject = 1; }
                    else if (lowerMember == "lastindexof") { stringFn = reinterpret_cast<uint64_t>(jit_string_last_index_of); stringRet = 0; requiredAfterObject = 1; }
                    else if (lowerMember == "count") { stringFn = reinterpret_cast<uint64_t>(jit_string_count); stringRet = 0; requiredAfterObject = 1; }
                    else if (lowerMember == "startswith") { stringFn = reinterpret_cast<uint64_t>(jit_string_starts_with); stringRet = 0; requiredAfterObject = 1; }
                    else if (lowerMember == "endswith") { stringFn = reinterpret_cast<uint64_t>(jit_string_ends_with); stringRet = 0; requiredAfterObject = 1; }
                    else if (lowerMember == "length" || lowerMember == "bytelength") { stringFn = reinterpret_cast<uint64_t>(jit_string_length); stringRet = 0; requiredAfterObject = 0; }
                    else if (lowerMember == "join") { stringFn = reinterpret_cast<uint64_t>(jit_string_join); requiredAfterObject = 1; }
                    else if (lowerMember == "repeat") { stringFn = reinterpret_cast<uint64_t>(jit_string_repeat); requiredAfterObject = 1; }
                    else if (lowerMember == "splitjoin") { stringFn = reinterpret_cast<uint64_t>(jit_string_join_parts_fast); requiredAfterObject = 2; }
                    else if (lowerMember == "isvalidutf8") { stringFn = reinterpret_cast<uint64_t>(jit_string_is_valid_utf8); stringRet = 0; requiredAfterObject = 0; }
                    if (requiredAfterObject >= 0) {
                        int32_t objSlot = allocateStackSlot();
                        emitStoreDisp32(buf, X64Reg::RBP, objSlot, objVal.valueReg);
                        freeReg(objVal.valueReg);
                        freeReg(objVal.typeReg);
                        std::vector<int32_t> slots = {objSlot};
                        for (int i = 0; i < requiredAfterObject; ++i) {
                            int32_t slot = allocateStackSlot();
                            if (static_cast<size_t>(i) < node.children.size()) {
                                JITValue arg = compileExpr(ast, node.children[i]);
                                emitStoreDisp32(buf, X64Reg::RBP, slot, arg.valueReg);
                                freeReg(arg.valueReg);
                                freeReg(arg.typeReg);
                            } else {
                                buf.emit8(0x48); buf.emit8(0xC7); buf.emit8(0x85);
                                buf.emit32(static_cast<uint32_t>(slot));
                                buf.emit32(0);
                            }
                            slots.push_back(slot);
                        }
                        return emitNativeCall(stringFn, slots, stringRet);
                    }
                }
                
