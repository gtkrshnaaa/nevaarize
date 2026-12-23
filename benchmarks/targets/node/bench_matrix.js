'use strict';

const fs = require('fs');
const MOD = 1000003;

function noop() { return 0; }

function intMix(n, seed) {
  let acc = 0;
  for (let i = 0; i < n; i++) {
    acc = (acc * 7 + (i % 97) + seed) % MOD;
  }
  return acc;
}

function intDivmod(n, seed) {
  let acc = 0;
  for (let i = 0; i < n; i++) {
    const a = i * 37 + seed;
    const b = (i % 89) + 7;
    acc = (acc + Math.floor(a / b) + (a % b)) % MOD;
  }
  return acc;
}

function floatOps(n) {
  let val = 0.0;
  for (let i = 0; i < n; i++) val += 1.5;
  return Math.trunc(val) % MOD;
}

function arraySum(n, seed) {
  const arr = new Array(n);
  let sum = 0;
  for (let i = 0; i < n; i++) {
    arr[i] = (i * 3 + seed) % 101;
    sum = (sum + arr[i]) % MOD;
  }
  return sum;
}

function arrayMap(n, seed) {
  const arr = new Array(n);
  for (let i = 0; i < n; i++) arr[i] = (i + seed) % 1000;
  let sum = 0;
  for (let i = 0; i < n; i++) {
    arr[i] = (arr[i] * 5 + 3) % MOD;
    sum = (sum + arr[i]) % MOD;
  }
  return sum;
}

function arraySort(n, seed) {
  const arr = new Array(n);
  for (let i = 0; i < n; i++) arr[i] = (i * 73 + seed * 19) % 1009;
  for (let i = 1; i < n; i++) {
    const key = arr[i];
    let j = i - 1;
    while (j >= 0 && arr[j] > key) {
      arr[j + 1] = arr[j];
      j--;
    }
    arr[j + 1] = key;
  }
  let acc = 0;
  for (let i = 0; i < n; i++) {
    acc = (acc + arr[i] * ((i % 13) + 1)) % MOD;
  }
  return acc;
}

function arrayMatmul(n, seed) {
  const cells = n * n;
  const a = new Array(cells);
  const b = new Array(cells);
  const c = new Array(cells).fill(0);
  for (let i = 0; i < n; i++) {
    for (let j = 0; j < n; j++) {
      const idx = i * n + j;
      a[idx] = (i * n + j + seed) % 17;
      b[idx] = (i * 7 + j * 3 + seed) % 13;
    }
  }
  for (let i = 0; i < n; i++) {
    for (let k = 0; k < n; k++) {
      const av = a[i * n + k];
      for (let j = 0; j < n; j++) {
        const idx = i * n + j;
        c[idx] = (c[idx] + av * b[k * n + j]) % MOD;
      }
    }
  }
  let acc = 0;
  for (let idx = 0; idx < cells; idx++) acc = (acc + c[idx]) % MOD;
  return acc;
}

function arrayStencil(n, seed) {
  let a = new Array(n);
  let b = new Array(n);
  for (let i = 0; i < n; i++) a[i] = (i * 5 + seed) % 97;
  for (let pass = 0; pass < 4; pass++) {
    for (let i = 0; i < n; i++) {
      const left = a[(i + n - 1) % n];
      const right = a[(i + 1) % n];
      b[i] = (a[i] + left + right) % MOD;
    }
    const tmp = a;
    a = b;
    b = tmp;
  }
  let acc = 0;
  for (let i = 0; i < n; i++) acc = (acc + a[i]) % MOD;
  return acc;
}

function stringAppend(n) {
  let s = '';
  for (let i = 0; i < n; i++) s += 'ab';
  let checksum = 5381;
  for (let i = 0; i < s.length; i++) checksum = (checksum * 33 + s.charCodeAt(i)) % MOD;
  return checksum;
}

function stringHash(n, seed) {
  let h = 5381;
  for (let i = 0; i < n; i++) {
    const byteVal = ((i * 17 + seed) % 26) + 65;
    h = (h * 33 + byteVal) % MOD;
  }
  return h;
}

function stringSplitJoin(n) {
  const parts = new Array(n);
  for (let i = 0; i < n; i++) parts[i] = String(i);
  const text = parts.join(',');
  const splitParts = text.split(',');
  const joined = splitParts.join('|');
  let checksum = 5381;
  for (let i = 0; i < joined.length; i++) checksum = (checksum * 33 + joined.charCodeAt(i)) % MOD;
  return checksum;
}

function mapInt(n, seed) {
  const map = new Map();
  for (let i = 0; i < n; i++) map.set(i, (i * 7 + seed) % 1000);
  let acc = 0;
  for (let i = 0; i < n; i++) {
    if (!map.has(i)) throw new Error('map_int lookup failed');
    acc = (acc + map.get(i)) % MOD;
  }
  return acc;
}

function mapString(n, seed) {
  const map = new Map();
  for (let i = 0; i < n; i++) map.set('k' + i, (i * 3 + seed) % 1000);
  let acc = 0;
  for (let i = 0; i < n; i++) {
    const key = 'k' + i;
    if (!map.has(key)) throw new Error('map_string lookup failed');
    acc = (acc + map.get(key)) % MOD;
  }
  return acc;
}

function queueOps(n, seed) {
  const queue = new Array(n);
  for (let i = 0; i < n; i++) queue[i] = (i * 3 + seed) % 1000;
  let acc = 0;
  for (let head = 0; head < n; head++) acc = (acc + queue[head]) % MOD;
  return acc;
}

function fib(n) {
  if (n < 2) return n;
  return fib(n - 1) + fib(n - 2);
}

function controlFib(n) { return fib(n) % MOD; }
function callHelper(x, seed) { return (x * 5 + seed + 1) % MOD; }
function callStep(x, seed) { return callHelper(x, seed); }

function controlCall(n, seed) {
  let acc = 0;
  for (let i = 0; i < n; i++) acc = callStep(acc, seed);
  return acc;
}

function allocChurn(n) {
  let acc = 0;
  for (let i = 0; i < n; i++) {
    const tmp = [i % 7, i % 11, i % 13];
    acc = (acc + tmp[0] + tmp[1] + tmp[2]) % MOD;
  }
  return acc;
}

function algoSieve(n) {
  const composite = new Uint8Array(n + 1);
  let count = 0;
  let sumMod = 0;
  for (let i = 2; i <= n; i++) {
    if (!composite[i]) {
      count++;
      sumMod = (sumMod + i) % MOD;
      if (i * i <= n) {
        for (let j = i * i; j <= n; j += i) composite[j] = 1;
      }
    }
  }
  return (count + sumMod) % MOD;
}

function algoKnapsack(n, seed) {
  const capacity = n * 4;
  const dp = new Int32Array(capacity + 1);
  for (let i = 0; i < n; i++) {
    const weight = ((i * 7 + seed) % 20) + 1;
    const value = ((i * 13 + seed) % 50) + 1;
    for (let w = capacity; w >= weight; w--) {
      const cand = dp[w - weight] + value;
      if (cand > dp[w]) dp[w] = cand;
    }
  }
  return dp[capacity] % MOD;
}

function algoLcs(n, seed) {
  const a = new Uint8Array(n);
  const b = new Uint8Array(n);
  for (let i = 0; i < n; i++) {
    a[i] = 65 + ((i * 7 + seed) % 4);
    b[i] = 65 + ((i * 11 + seed * 3) % 4);
  }
  let prev = new Int32Array(n + 1);
  let cur = new Int32Array(n + 1);
  for (let i = 1; i <= n; i++) {
    cur[0] = 0;
    for (let j = 1; j <= n; j++) {
      if (a[i - 1] === b[j - 1]) {
        cur[j] = prev[j - 1] + 1;
      } else {
        cur[j] = Math.max(cur[j - 1], prev[j]);
      }
    }
    const tmp = prev;
    prev = cur;
    cur = tmp;
  }
  return prev[n] % MOD;
}

function cryptoLcg(n, seed) {
  let state = seed + 1;
  let acc = 0;
  for (let i = 0; i < n; i++) {
    state = (state * 48271 + 1) % 2147483647;
    acc = (acc + (state % MOD)) % MOD;
  }
  return acc;
}

function ioFile(n, seed) {
  const path = '/tmp/neva_bench_js_io_' + process.pid + '_' + seed + '.tmp';
  const buf = Buffer.alloc(n);
  for (let i = 0; i < n; i++) buf[i] = 65 + ((i * 7 + seed) % 26);
  fs.writeFileSync(path, buf);
  const read = fs.readFileSync(path);
  fs.unlinkSync(path);
  if (read.length !== n) throw new Error('io_file read length mismatch');
  let acc = 0;
  for (let i = 0; i < n; i++) acc = (acc + read[i]) % MOD;
  return (acc + read.length) % MOD;
}

function jsonOps(n, seed) {
  const items = new Array(n);
  for (let i = 0; i < n; i++) items[i] = i;
  const doc = JSON.stringify({ seed: seed, items: items });
  const parsed = JSON.parse(doc);
  let sum = parsed.seed;
  for (let i = 0; i < parsed.items.length; i++) sum = (sum + parsed.items[i]) % MOD;
  return sum % MOD;
}

function runOp(op, n, seed) {
  switch (op) {
    case 'noop': return noop();
    case 'int_mix': return intMix(n, seed);
    case 'int_divmod': return intDivmod(n, seed);
    case 'float_ops': return floatOps(n);
    case 'array_sum': return arraySum(n, seed);
    case 'array_map': return arrayMap(n, seed);
    case 'array_sort': return arraySort(n, seed);
    case 'array_matmul': return arrayMatmul(n, seed);
    case 'array_stencil': return arrayStencil(n, seed);
    case 'string_append': return stringAppend(n);
    case 'string_hash': return stringHash(n, seed);
    case 'string_split_join': return stringSplitJoin(n);
    case 'map_int': return mapInt(n, seed);
    case 'map_string': return mapString(n, seed);
    case 'queue_ops': return queueOps(n, seed);
    case 'control_fib': return controlFib(n);
    case 'control_call': return controlCall(n, seed);
    case 'alloc_churn': return allocChurn(n);
    case 'algo_sieve': return algoSieve(n);
    case 'algo_knapsack': return algoKnapsack(n, seed);
    case 'algo_lcs': return algoLcs(n, seed);
    case 'crypto_lcg': return cryptoLcg(n, seed);
    case 'io_file': return ioFile(n, seed);
    case 'json_ops': return jsonOps(n, seed);
    default:
      process.stderr.write('unknown op: ' + op + '\n');
      process.exit(2);
  }
}

const input = fs.readFileSync(0, 'utf8');
const lines = input.split(/\r?\n/);
let output = '';
for (const raw of lines) {
  const line = raw.trim();
  if (!line) continue;
  const fields = line.split(/\s+/);
  if (fields.length !== 3) continue;
  const op = fields[0];
  const n = Number(fields[1]);
  const seed = Number(fields[2]);
  const warm = runOp(op, n, seed);
  const start = process.hrtime.bigint();
  const checksum = runOp(op, n, seed);
  const elapsed = Number(process.hrtime.bigint() - start);
  if (warm !== checksum) {
    process.stderr.write('warmup mismatch for ' + op + '\n');
    process.exit(1);
  }
  if (checksum < 0 || checksum >= MOD) {
    process.stderr.write('checksum out of range for ' + op + '\n');
    process.exit(1);
  }
  output += op + ' ' + n + ' ' + seed + ' ' + checksum + ' ' + (elapsed > 0 ? elapsed : 1) + '\n';
}
process.stdout.write(output);
