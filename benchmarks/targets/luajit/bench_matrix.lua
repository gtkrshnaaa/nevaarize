local ffi = require("ffi")

ffi.cdef[[
struct neva_timespec { long tv_sec; long tv_nsec; };
int clock_gettime(int clk_id, struct neva_timespec *tp);
]]

local MOD = 1000003
local ts = ffi.new("struct neva_timespec")

local function now_ns()
    ffi.C.clock_gettime(1, ts)
    return tonumber(ts.tv_sec) * 1000000000 + tonumber(ts.tv_nsec)
end

local function op_noop(n, seed) return 0 end

local function op_int_mix(n, seed)
    local acc = 0
    for i = 0, n - 1 do
        acc = (acc * 7 + (i % 97) + seed) % MOD
    end
    return acc
end

local function op_int_divmod(n, seed)
    local acc = 0
    for i = 0, n - 1 do
        local a = i * 37 + seed
        local b = (i % 89) + 7
        acc = (acc + math.floor(a / b) + (a % b)) % MOD
    end
    return acc
end

local function op_float_ops(n, seed)
    local val = 0.0
    for i = 0, n - 1 do
        val = val + 1.5
    end
    return math.floor(val) % MOD
end

local function op_array_sum(n, seed)
    local arr = {}
    local sum = 0
    for i = 0, n - 1 do
        local value = (i * 3 + seed) % 101
        arr[i] = value
        sum = (sum + value) % MOD
    end
    return sum
end

local function op_array_map(n, seed)
    local arr = {}
    for i = 0, n - 1 do
        arr[i] = (i + seed) % 1000
    end
    local sum = 0
    for i = 0, n - 1 do
        arr[i] = (arr[i] * 5 + 3) % MOD
        sum = (sum + arr[i]) % MOD
    end
    return sum
end

local function op_array_sort(n, seed)
    local arr = {}
    for i = 0, n - 1 do
        arr[i] = (i * 73 + seed * 19) % 1009
    end
    for i = 1, n - 1 do
        local key = arr[i]
        local j = i - 1
        while j >= 0 and arr[j] > key do
            arr[j + 1] = arr[j]
            j = j - 1
        end
        arr[j + 1] = key
    end
    local acc = 0
    for i = 0, n - 1 do
        acc = (acc + arr[i] * ((i % 13) + 1)) % MOD
    end
    return acc
end

local function op_array_matmul(n, seed)
    local cells = n * n
    local a = {}
    local b = {}
    local c = {}
    for i = 0, n - 1 do
        for j = 0, n - 1 do
            local idx = i * n + j
            a[idx] = (i * n + j + seed) % 17
            b[idx] = (i * 7 + j * 3 + seed) % 13
            c[idx] = 0
        end
    end
    for i = 0, n - 1 do
        for k = 0, n - 1 do
            local av = a[i * n + k]
            for j = 0, n - 1 do
                local idx = i * n + j
                c[idx] = (c[idx] + av * b[k * n + j]) % MOD
            end
        end
    end
    local acc = 0
    for idx = 0, cells - 1 do
        acc = (acc + c[idx]) % MOD
    end
    return acc
end

local function op_array_stencil(n, seed)
    local a = {}
    local b = {}
    for i = 0, n - 1 do
        a[i] = (i * 5 + seed) % 97
    end
    for pass = 1, 4 do
        for i = 0, n - 1 do
            local left = a[(i + n - 1) % n]
            local right = a[(i + 1) % n]
            b[i] = (a[i] + left + right) % MOD
        end
        a, b = b, a
    end
    local acc = 0
    for i = 0, n - 1 do
        acc = (acc + a[i]) % MOD
    end
    return acc
end

local function op_string_append(n, seed)
    local s = ""
    for i = 0, n - 1 do
        s = s .. "ab"
    end
    local checksum = 5381
    for i = 1, #s do
        checksum = (checksum * 33 + string.byte(s, i)) % MOD
    end
    return checksum
end

local function op_string_hash(n, seed)
    local h = 5381
    for i = 0, n - 1 do
        local byte = ((i * 17 + seed) % 26) + 65
        h = (h * 33 + byte) % MOD
    end
    return h
end

local function op_string_split_join(n, seed)
    local parts = {}
    for i = 0, n - 1 do
        parts[i + 1] = tostring(i)
    end
    local text = table.concat(parts, ",")
    local split = {}
    for part in string.gmatch(text, "[^,]+") do
        split[#split + 1] = part
    end
    local joined = table.concat(split, "|")
    local checksum = 5381
    for i = 1, #joined do
        checksum = (checksum * 33 + string.byte(joined, i)) % MOD
    end
    return checksum
end

local function op_map_int(n, seed)
    local map = {}
    for i = 0, n - 1 do
        map[i] = (i * 7 + seed) % 1000
    end
    local acc = 0
    for i = 0, n - 1 do
        acc = (acc + map[i]) % MOD
    end
    return acc
end

local function op_map_string(n, seed)
    local map = {}
    for i = 0, n - 1 do
        map["k" .. i] = (i * 3 + seed) % 1000
    end
    local acc = 0
    for i = 0, n - 1 do
        acc = (acc + map["k" .. i]) % MOD
    end
    return acc
end

local function op_queue_ops(n, seed)
    local queue = {}
    for i = 0, n - 1 do
        queue[i] = (i * 3 + seed) % 1000
    end
    local acc = 0
    for i = 0, n - 1 do
        acc = (acc + queue[i]) % MOD
    end
    return acc
end

local function fib(n)
    if n < 2 then
        return n
    end
    return fib(n - 1) + fib(n - 2)
end

local function op_control_fib(n, seed)
    return fib(n) % MOD
end

local function call_helper(x, seed)
    return (x * 5 + seed + 1) % MOD
end

local function call_step(x, seed)
    return call_helper(x, seed)
end

local function op_control_call(n, seed)
    local acc = 0
    for i = 0, n - 1 do
        acc = call_step(acc, seed)
    end
    return acc
end

local function op_alloc_churn(n, seed)
    local acc = 0
    for i = 0, n - 1 do
        local tmp = {i % 7, i % 11, i % 13}
        acc = (acc + tmp[1] + tmp[2] + tmp[3]) % MOD
    end
    return acc
end

local function op_algo_sieve(n, seed)
    local composite = {}
    local count = 0
    local sumMod = 0
    for i = 2, n do
        if not composite[i] then
            count = count + 1
            sumMod = (sumMod + i) % MOD
            if i * i <= n then
                for j = i * i, n, i do
                    composite[j] = true
                end
            end
        end
    end
    return (count + sumMod) % MOD
end

local function op_algo_knapsack(n, seed)
    local capacity = n * 4
    local dp = {}
    for w = 0, capacity do
        dp[w] = 0
    end
    for i = 0, n - 1 do
        local weight = ((i * 7 + seed) % 20) + 1
        local value = ((i * 13 + seed) % 50) + 1
        for w = capacity, weight, -1 do
            local cand = dp[w - weight] + value
            if cand > dp[w] then
                dp[w] = cand
            end
        end
    end
    return dp[capacity] % MOD
end

local function op_algo_lcs(n, seed)
    local a = {}
    local b = {}
    for i = 0, n - 1 do
        a[i + 1] = 65 + ((i * 7 + seed) % 4)
        b[i + 1] = 65 + ((i * 11 + seed * 3) % 4)
    end
    local prev = {}
    local cur = {}
    for j = 0, n do
        prev[j] = 0
        cur[j] = 0
    end
    for i = 1, n do
        cur[0] = 0
        for j = 1, n do
            if a[i] == b[j] then
                cur[j] = prev[j - 1] + 1
            else
                local left = cur[j - 1]
                local up = prev[j]
                if left > up then
                    cur[j] = left
                else
                    cur[j] = up
                end
            end
        end
        prev, cur = cur, prev
    end
    return prev[n] % MOD
end

local function op_crypto_lcg(n, seed)
    local state = seed + 1
    local acc = 0
    for i = 0, n - 1 do
        state = (state * 48271 + 1) % 2147483647
        acc = (acc + (state % MOD)) % MOD
    end
    return acc
end

local function op_io_file(n, seed)
    local path = "/tmp/neva_bench_lua_io_" .. tostring(seed) .. ".tmp"
    local chars = {}
    for i = 0, n - 1 do
        chars[i + 1] = string.char(65 + ((i * 7 + seed) % 26))
    end
    local buf = table.concat(chars)
    local out = assert(io.open(path, "wb"))
    assert(out:write(buf))
    out:close()
    local inp = assert(io.open(path, "rb"))
    local read = inp:read("*a")
    inp:close()
    os.remove(path)
    if #read ~= n then
        io.stderr:write("io_file read length mismatch\n")
        os.exit(1)
    end
    local acc = 0
    for i = 1, #read do
        acc = (acc + string.byte(read, i)) % MOD
    end
    return (acc + #read) % MOD
end

local function run_op(op, n, seed)
    if op == "noop" then return op_noop(n, seed)
    elseif op == "int_mix" then return op_int_mix(n, seed)
    elseif op == "int_divmod" then return op_int_divmod(n, seed)
    elseif op == "float_ops" then return op_float_ops(n, seed)
    elseif op == "array_sum" then return op_array_sum(n, seed)
    elseif op == "array_map" then return op_array_map(n, seed)
    elseif op == "array_sort" then return op_array_sort(n, seed)
    elseif op == "array_matmul" then return op_array_matmul(n, seed)
    elseif op == "array_stencil" then return op_array_stencil(n, seed)
    elseif op == "string_append" then return op_string_append(n, seed)
    elseif op == "string_hash" then return op_string_hash(n, seed)
    elseif op == "string_split_join" then return op_string_split_join(n, seed)
    elseif op == "map_int" then return op_map_int(n, seed)
    elseif op == "map_string" then return op_map_string(n, seed)
    elseif op == "queue_ops" then return op_queue_ops(n, seed)
    elseif op == "control_fib" then return op_control_fib(n, seed)
    elseif op == "control_call" then return op_control_call(n, seed)
    elseif op == "alloc_churn" then return op_alloc_churn(n, seed)
    elseif op == "algo_sieve" then return op_algo_sieve(n, seed)
    elseif op == "algo_knapsack" then return op_algo_knapsack(n, seed)
    elseif op == "algo_lcs" then return op_algo_lcs(n, seed)
    elseif op == "crypto_lcg" then return op_crypto_lcg(n, seed)
    elseif op == "io_file" then return op_io_file(n, seed)
    else
        io.stderr:write("unknown op: " .. op .. "\n")
        os.exit(2)
    end
end

local input = io.read("*a") or ""
local output = {}
for line in string.gmatch(input, "[^\r\n]+") do
    local op, nText, seedText = string.match(line, "^(%S+)%s+(%S+)%s+(%S+)$")
    if op then
        local n = tonumber(nText)
        local seed = tonumber(seedText)
        local warm = run_op(op, n, seed)
        local start = now_ns()
        local checksum = run_op(op, n, seed)
        local elapsed = now_ns() - start
        if elapsed <= 0 then elapsed = 1 end
        if warm ~= checksum then
            io.stderr:write("warmup mismatch for " .. op .. "\n")
            os.exit(1)
        end
        if checksum < 0 or checksum >= MOD then
            io.stderr:write("checksum out of range for " .. op .. "\n")
            os.exit(1)
        end
        output[#output + 1] = op .. " " .. n .. " " .. seed .. " " .. checksum .. " " .. elapsed
    end
end
io.write(table.concat(output, "\n"))
if #output > 0 then io.write("\n") end
io.flush()
