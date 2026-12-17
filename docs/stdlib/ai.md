# Standard Library: `ai`

The `ai` module provides a deep learning runtime for constructing, training, optimizing, and serializing neural network architectures and performing multi-dimensional tensor operations.

```nva
import stdlib ai as nn
```

## 1. Model Lifecycle

### `nn.Sequential(layers)`
Instantiates a feed-forward sequential neural network container from an array of layer definitions (for example `[nn.Linear(2, 4), nn.Layer("relu"), nn.Linear(4, 2), nn.Layer("softmax")]`). Compact array layer specs such as `[["linear", 2, 4], ["relu"]]` are also accepted. Returns a model handle/id.

### Model Object Methods and Module Helpers
A model handle provides:
- `model.predict(input)`: Executes forward inference. Accepts a 1D feature array or 2D batch tensor `[[...], [...]]` and returns output predictions.
- `model.train(xTrain, yTrain, config)`: Executes multi-epoch backpropagation training. `config` is the array `[epochs, learningRate, optimizer, loss]`, for example `[100, 0.05, "adam", "crossentropy"]`, with optimizers `"sgd"` or `"adam"` and losses `"mse"` or `"crossentropy"`.
- `model.save(filePath)`: Serializes model architecture, weights, and training metrics into a binary `.nmod` file.
- `model.numLayers()`: Returns the total count of configured layers.
- `model.info()`: Returns architecture metadata and parameter counts.

Module-level helpers mirror the model operations: `nn.predict(modelId, input)`, `nn.train(modelId, xTrain, yTrain, config)`, `nn.saveModel(modelId, filePath)`, and `nn.loadModel(filePath)`. Save/load require filesystem capability bits.

```nva
import stdlib ai as nn

model = nn.Sequential([
    nn.Linear(2, 4),
    nn.Layer("relu"),
    nn.Linear(4, 2),
    nn.Layer("softmax")
])
config = [100, 0.05, "adam", "crossentropy"]
loss = model.train(xTrain, yTrain, config)
output = model.predict([0.5, 0.5])
saved = model.save("models/classifier.nmod")

loaded = nn.loadModel("models/classifier.nmod")
output = nn.predict(loaded, [0.5, 1.2])
```

## 2. Layer Constructors

- `nn.Linear(inFeatures, outFeatures)`: Fully connected dense projection layer with learnable weights and biases.
- `nn.Layer(type, ...)`: General layer specification using string type names such as `"linear"`, `"relu"`, `"sigmoid"`, and `"softmax"`.
- `nn.Dropout(dropRate)`: Regularization layer applying inverted dropout during training.
- `nn.LayerNorm(normalizedShape)`: Layer normalization stabilizing hidden representation distributions.
- `nn.Embedding(vocabSize, embeddingDim)`: Token embedding lookup table mapping categorical indices to continuous latent vectors.

## 3. Activation Functions

- `nn.ReLU(tensor)`: Rectified Linear Unit, `max(0, x)`.
- `nn.LeakyReLU(tensor, alpha)`: Leaky ReLU with slope `alpha` for negative inputs.
- `nn.GELU(tensor)`: Gaussian Error Linear Unit activation with fast approximation.
- `nn.SiLU(tensor)`: Sigmoid Linear Unit (Swish activation), `x * sigmoid(x)`.
- `nn.Sigmoid(tensor)`: Logistic sigmoid curve, `1 / (1 + exp(-x))`.
- `nn.Tanh(tensor)`: Hyperbolic tangent activation, `tanh(x)`.
- `nn.Softmax(tensor)`: Normalized exponential probability distribution across logits.

## 4. Loss Functions

- `nn.MSELoss(prediction, target)`: Mean Squared Error loss.
- `nn.L1Loss(prediction, target)`: Mean Absolute Error loss.
- `nn.BCELoss(prediction, target)`: Binary Cross Entropy loss for classification.
- `nn.CrossEntropyLoss(logits, targetClass)`: Multi-class negative log-likelihood loss.
- `nn.HuberLoss(prediction, target, delta)`: Smooth L1 / Huber robust regression loss.

## 5. Tensor Algebra & Generative Utilities

- `nn.Zeros(size)` / `nn.Ones(size)`: Initializes tensor filled with 0.0 or 1.0.
- `nn.RandN(size)` / `nn.RandU(size)`: Generates Gaussian normal or uniform random tensors.
- `nn.MatMul(matrixA, matrixB)`: Performs hardware-accelerated 2D matrix multiplication.
- `nn.Transpose(matrix)`: Transposes dimensions of a 2D matrix.
- `nn.Dot(vecA, vecB)`: Computes vector inner dot product.
- `nn.OneHot(classIndex, numClasses)`: Generates a one-hot categorical vector.
- `nn.TopK(probabilities, k)`: Returns the top `k` indices sorted by probability.
- `nn.SampleToken(probabilities, temperature)`: Performs stochastic token sampling using temperature scaling.
- `nn.ClipGradNorm(gradients, maxNorm)`: Clips gradient vector norm to prevent gradient explosion.
