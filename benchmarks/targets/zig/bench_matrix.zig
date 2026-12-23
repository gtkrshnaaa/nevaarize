const std = @import("std");

const MOD: i64 = 1000003;
const TARGET_COUNT: usize = 4;
const alloc = std.heap.c_allocator;

fn noop(_: i64, _: i64) i64 {
    return 0;
}

fn intMix(n: i64, seed: i64) i64 {
    var acc: i64 = 0;
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        acc = @mod(acc * 7 + @mod(i, 97) + seed, MOD);
    }
    return acc;
}

fn intDivmod(n: i64, seed: i64) i64 {
    var acc: i64 = 0;
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        const a = i * 37 + seed;
        const b = @mod(i, 89) + 7;
        acc = @mod(acc + @divTrunc(a, b) + @mod(a, b), MOD);
    }
    return acc;
}

fn floatOps(n: i64, _: i64) i64 {
    var val: f64 = 0.0;
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        val += 1.5;
    }
    return @mod(@as(i64, @intFromFloat(val)), MOD);
}

fn arraySum(n: i64, seed: i64) !i64 {
    const arr = try alloc.alloc(i64, @intCast(n));
    defer alloc.free(arr);
    var sum: i64 = 0;
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        const value = @mod(i * 3 + seed, 101);
        arr[@intCast(i)] = value;
        sum = @mod(sum + value, MOD);
    }
    return sum;
}

fn arrayMap(n: i64, seed: i64) !i64 {
    const arr = try alloc.alloc(i64, @intCast(n));
    defer alloc.free(arr);
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        arr[@intCast(i)] = @mod(i + seed, 1000);
    }
    var sum: i64 = 0;
    i = 0;
    while (i < n) : (i += 1) {
        arr[@intCast(i)] = @mod(arr[@intCast(i)] * 5 + 3, MOD);
        sum = @mod(sum + arr[@intCast(i)], MOD);
    }
    return sum;
}

fn arraySort(n: i64, seed: i64) !i64 {
    const arr = try alloc.alloc(i64, @intCast(n));
    defer alloc.free(arr);
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        arr[@intCast(i)] = @mod(i * 73 + seed * 19, 1009);
    }
    i = 1;
    while (i < n) : (i += 1) {
        const key = arr[@intCast(i)];
        var j = i - 1;
        while (j >= 0 and arr[@intCast(j)] > key) : (j -= 1) {
            arr[@intCast(j + 1)] = arr[@intCast(j)];
        }
        arr[@intCast(j + 1)] = key;
    }
    var acc: i64 = 0;
    i = 0;
    while (i < n) : (i += 1) {
        acc = @mod(acc + arr[@intCast(i)] * (@mod(i, 13) + 1), MOD);
    }
    return acc;
}

fn arrayMatmul(n: i64, seed: i64) !i64 {
    const cells: usize = @intCast(n * n);
    const a = try alloc.alloc(i64, cells);
    const b = try alloc.alloc(i64, cells);
    const c = try alloc.alloc(i64, cells);
    defer alloc.free(a);
    defer alloc.free(b);
    defer alloc.free(c);
    @memset(c, 0);
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        var j: i64 = 0;
        while (j < n) : (j += 1) {
            const idx: usize = @intCast(i * n + j);
            a[idx] = @mod(i * n + j + seed, 17);
            b[idx] = @mod(i * 7 + j * 3 + seed, 13);
        }
    }
    i = 0;
    while (i < n) : (i += 1) {
        var k: i64 = 0;
        while (k < n) : (k += 1) {
            const av = a[@intCast(i * n + k)];
            var j: i64 = 0;
            while (j < n) : (j += 1) {
                const idx: usize = @intCast(i * n + j);
                c[idx] = @mod(c[idx] + av * b[@intCast(k * n + j)], MOD);
            }
        }
    }
    var acc: i64 = 0;
    var idx: usize = 0;
    while (idx < cells) : (idx += 1) {
        acc = @mod(acc + c[idx], MOD);
    }
    return acc;
}

fn arrayStencil(n: i64, seed: i64) !i64 {
    const a0 = try alloc.alloc(i64, @intCast(n));
    const b0 = try alloc.alloc(i64, @intCast(n));
    defer alloc.free(a0);
    defer alloc.free(b0);
    var a = a0;
    var b = b0;
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        a[@intCast(i)] = @mod(i * 5 + seed, 97);
    }
    var pass: usize = 0;
    while (pass < 4) : (pass += 1) {
        i = 0;
        while (i < n) : (i += 1) {
            const left = a[@intCast(@mod(i + n - 1, n))];
            const right = a[@intCast(@mod(i + 1, n))];
            b[@intCast(i)] = @mod(a[@intCast(i)] + left + right, MOD);
        }
        const tmp = a;
        a = b;
        b = tmp;
    }
    var acc: i64 = 0;
    i = 0;
    while (i < n) : (i += 1) {
        acc = @mod(acc + a[@intCast(i)], MOD);
    }
    return acc;
}

fn stringAppend(n: i64, _: i64) !i64 {
    var list = std.ArrayList(u8).init(alloc);
    defer list.deinit();
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        try list.appendSlice("ab");
    }
    var checksum: i64 = 5381;
    for (list.items) |byte| {
        checksum = @mod(checksum * 33 + @as(i64, byte), MOD);
    }
    return checksum;
}

fn stringHash(n: i64, seed: i64) i64 {
    var h: i64 = 5381;
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        const byte: i64 = @mod(i * 17 + seed, 26) + 65;
        h = @mod(h * 33 + byte, MOD);
    }
    return h;
}

fn stringSplitJoin(n: i64, _: i64) !i64 {
    var text = std.ArrayList(u8).init(alloc);
    defer text.deinit();
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        if (i > 0) try text.append(',');
        try text.writer().print("{d}", .{i});
    }
    var joined = std.ArrayList(u8).init(alloc);
    defer joined.deinit();
    var it = std.mem.splitScalar(u8, text.items, ',');
    var first = true;
    while (it.next()) |part| {
        if (!first) try joined.append('|');
        first = false;
        try joined.appendSlice(part);
    }
    var checksum: i64 = 5381;
    for (joined.items) |byte| {
        checksum = @mod(checksum * 33 + @as(i64, byte), MOD);
    }
    return checksum;
}

fn mapInt(n: i64, seed: i64) !i64 {
    var map = std.AutoHashMap(i64, i64).init(alloc);
    defer map.deinit();
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        try map.put(i, @mod(i * 7 + seed, 1000));
    }
    var acc: i64 = 0;
    i = 0;
    while (i < n) : (i += 1) {
        const value = map.get(i) orelse return error.MapLookupFailed;
        acc = @mod(acc + value, MOD);
    }
    return acc;
}

fn mapString(n: i64, seed: i64) !i64 {
    var keys = std.ArrayList([]u8).init(alloc);
    defer {
        for (keys.items) |key| alloc.free(key);
        keys.deinit();
    }
    var map = std.StringHashMap(i64).init(alloc);
    defer map.deinit();
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        const key = try std.fmt.allocPrint(alloc, "k{d}", .{i});
        try keys.append(key);
        try map.put(key, @mod(i * 3 + seed, 1000));
    }
    var acc: i64 = 0;
    var buf: [32]u8 = undefined;
    i = 0;
    while (i < n) : (i += 1) {
        const key = try std.fmt.bufPrint(&buf, "k{d}", .{i});
        const value = map.get(key) orelse return error.MapLookupFailed;
        acc = @mod(acc + value, MOD);
    }
    return acc;
}

fn queueOps(n: i64, seed: i64) !i64 {
    const queue = try alloc.alloc(i64, @intCast(n));
    defer alloc.free(queue);
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        queue[@intCast(i)] = @mod(i * 3 + seed, 1000);
    }
    var acc: i64 = 0;
    var head: usize = 0;
    while (head < queue.len) : (head += 1) {
        acc = @mod(acc + queue[head], MOD);
    }
    return acc;
}

fn fib(n: i64) i64 {
    if (n < 2) return n;
    return fib(n - 1) + fib(n - 2);
}

fn controlFib(n: i64, _: i64) i64 {
    return @mod(fib(n), MOD);
}

fn callHelper(x: i64, seed: i64) i64 {
    return @mod(x * 5 + seed + 1, MOD);
}

fn callStep(x: i64, seed: i64) i64 {
    return callHelper(x, seed);
}

fn controlCall(n: i64, seed: i64) i64 {
    var acc: i64 = 0;
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        acc = callStep(acc, seed);
    }
    return acc;
}

fn allocChurn(n: i64, _: i64) !i64 {
    var acc: i64 = 0;
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        const tmp = try alloc.alloc(i64, 3);
        tmp[0] = @mod(i, 7);
        tmp[1] = @mod(i, 11);
        tmp[2] = @mod(i, 13);
        acc = @mod(acc + tmp[0] + tmp[1] + tmp[2], MOD);
        alloc.free(tmp);
    }
    return acc;
}

fn algoSieve(n: i64, _: i64) !i64 {
    const composite = try alloc.alloc(u8, @intCast(n + 1));
    defer alloc.free(composite);
    @memset(composite, 0);
    var count: i64 = 0;
    var sumMod: i64 = 0;
    var i: i64 = 2;
    while (i <= n) : (i += 1) {
        if (composite[@intCast(i)] == 0) {
            count += 1;
            sumMod = @mod(sumMod + i, MOD);
            if (i * i <= n) {
                var j = i * i;
                while (j <= n) : (j += i) {
                    composite[@intCast(j)] = 1;
                }
            }
        }
    }
    return @mod(count + sumMod, MOD);
}

fn algoKnapsack(n: i64, seed: i64) !i64 {
    const capacity = n * 4;
    const dp = try alloc.alloc(i64, @intCast(capacity + 1));
    defer alloc.free(dp);
    @memset(dp, 0);
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        const weight = @mod(i * 7 + seed, 20) + 1;
        const value = @mod(i * 13 + seed, 50) + 1;
        var w = capacity;
        while (w >= weight) : (w -= 1) {
            const cand = dp[@intCast(w - weight)] + value;
            if (cand > dp[@intCast(w)]) {
                dp[@intCast(w)] = cand;
            }
        }
    }
    return @mod(dp[@intCast(capacity)], MOD);
}

fn algoLcs(n: i64, seed: i64) !i64 {
    const a = try alloc.alloc(u8, @intCast(n));
    const b = try alloc.alloc(u8, @intCast(n));
    const prev0 = try alloc.alloc(i64, @intCast(n + 1));
    const cur0 = try alloc.alloc(i64, @intCast(n + 1));
    defer alloc.free(a);
    defer alloc.free(b);
    defer alloc.free(prev0);
    defer alloc.free(cur0);
    var prev = prev0;
    var cur = cur0;
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        a[@intCast(i)] = @intCast(65 + @mod(i * 7 + seed, 4));
        b[@intCast(i)] = @intCast(65 + @mod(i * 11 + seed * 3, 4));
    }
    @memset(prev, 0);
    @memset(cur, 0);
    i = 1;
    while (i <= n) : (i += 1) {
        cur[0] = 0;
        var j: i64 = 1;
        while (j <= n) : (j += 1) {
            if (a[@intCast(i - 1)] == b[@intCast(j - 1)]) {
                cur[@intCast(j)] = prev[@intCast(j - 1)] + 1;
            } else {
                const left = cur[@intCast(j - 1)];
                const up = prev[@intCast(j)];
                cur[@intCast(j)] = if (left > up) left else up;
            }
        }
        const tmp = prev;
        prev = cur;
        cur = tmp;
    }
    return @mod(prev[@intCast(n)], MOD);
}

fn cryptoLcg(n: i64, seed: i64) i64 {
    var state = seed + 1;
    var acc: i64 = 0;
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        state = @mod(state * 48271 + 1, 2147483647);
        acc = @mod(acc + @mod(state, MOD), MOD);
    }
    return acc;
}

fn ioFile(n: i64, seed: i64) !i64 {
    const path = try std.fmt.allocPrint(alloc, "/tmp/neva_bench_zig_io_{d}.tmp", .{seed});
    defer alloc.free(path);
    const buf = try alloc.alloc(u8, @intCast(n));
    defer alloc.free(buf);
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        buf[@intCast(i)] = @intCast(65 + @mod(i * 7 + seed, 26));
    }
    const out = try std.fs.createFileAbsolute(path, .{});
    try out.writeAll(buf);
    out.close();
    const inp = try std.fs.openFileAbsolute(path, .{});
    const read = try inp.readToEndAlloc(alloc, @intCast(n + 1));
    inp.close();
    defer alloc.free(read);
    try std.fs.deleteFileAbsolute(path);
    if (read.len != buf.len) return error.IoFileLengthMismatch;
    var acc: i64 = 0;
    for (read) |byte| {
        acc = @mod(acc + @as(i64, byte), MOD);
    }
    return @mod(acc + @as(i64, @intCast(read.len)), MOD);
}

const WorkerArgs = struct {
    worker: i64,
    n: i64,
    seed: i64,
    result: *i64,
};

fn threadWorker(args: WorkerArgs) void {
    var acc: i64 = 0;
    var i: i64 = 0;
    while (i < args.n) : (i += 1) {
        const value = @mod(i * (args.worker + 1) + args.seed, 1000);
        acc = @mod(acc + value, MOD);
    }
    args.result.* = acc;
}

fn threadParallel(n: i64, seed: i64) !i64 {
    var results: [TARGET_COUNT]i64 = .{ 0, 0, 0, 0 };
    var threads: [TARGET_COUNT]std.Thread = undefined;
    var k: usize = 0;
    while (k < TARGET_COUNT) : (k += 1) {
        threads[k] = try std.Thread.spawn(.{}, threadWorker, .{WorkerArgs{
            .worker = @intCast(k),
            .n = n,
            .seed = seed,
            .result = &results[k],
        }});
    }
    for (threads) |thread| thread.join();
    var total: i64 = 0;
    for (results) |value| total = @mod(total + value, MOD);
    return total;
}

fn runOp(op: []const u8, n: i64, seed: i64) !i64 {
    if (std.mem.eql(u8, op, "noop")) return noop(n, seed);
    if (std.mem.eql(u8, op, "int_mix")) return intMix(n, seed);
    if (std.mem.eql(u8, op, "int_divmod")) return intDivmod(n, seed);
    if (std.mem.eql(u8, op, "float_ops")) return floatOps(n, seed);
    if (std.mem.eql(u8, op, "array_sum")) return arraySum(n, seed);
    if (std.mem.eql(u8, op, "array_map")) return arrayMap(n, seed);
    if (std.mem.eql(u8, op, "array_sort")) return arraySort(n, seed);
    if (std.mem.eql(u8, op, "array_matmul")) return arrayMatmul(n, seed);
    if (std.mem.eql(u8, op, "array_stencil")) return arrayStencil(n, seed);
    if (std.mem.eql(u8, op, "string_append")) return stringAppend(n, seed);
    if (std.mem.eql(u8, op, "string_hash")) return stringHash(n, seed);
    if (std.mem.eql(u8, op, "string_split_join")) return stringSplitJoin(n, seed);
    if (std.mem.eql(u8, op, "map_int")) return mapInt(n, seed);
    if (std.mem.eql(u8, op, "map_string")) return mapString(n, seed);
    if (std.mem.eql(u8, op, "queue_ops")) return queueOps(n, seed);
    if (std.mem.eql(u8, op, "control_fib")) return controlFib(n, seed);
    if (std.mem.eql(u8, op, "control_call")) return controlCall(n, seed);
    if (std.mem.eql(u8, op, "alloc_churn")) return allocChurn(n, seed);
    if (std.mem.eql(u8, op, "algo_sieve")) return algoSieve(n, seed);
    if (std.mem.eql(u8, op, "algo_knapsack")) return algoKnapsack(n, seed);
    if (std.mem.eql(u8, op, "algo_lcs")) return algoLcs(n, seed);
    if (std.mem.eql(u8, op, "crypto_lcg")) return cryptoLcg(n, seed);
    if (std.mem.eql(u8, op, "io_file")) return ioFile(n, seed);
    if (std.mem.eql(u8, op, "thread_parallel")) return threadParallel(n, seed);
    std.debug.print("unknown op: {s}\n", .{op});
    std.process.exit(2);
}

pub fn main() !void {
    const input = try std.io.getStdIn().readToEndAlloc(alloc, 1 << 20);
    defer alloc.free(input);
    var output = std.ArrayList(u8).init(alloc);
    defer output.deinit();
    var lines = std.mem.splitScalar(u8, input, '\n');
    while (lines.next()) |raw| {
        const line = std.mem.trim(u8, raw, " \t\r");
        if (line.len == 0) continue;
        var tokens = std.mem.tokenizeAny(u8, line, " \t");
        const op = tokens.next() orelse continue;
        const nText = tokens.next() orelse continue;
        const seedText = tokens.next() orelse continue;
        const n = try std.fmt.parseInt(i64, nText, 10);
        const seed = try std.fmt.parseInt(i64, seedText, 10);
        const warm = try runOp(op, n, seed);
        var timer = try std.time.Timer.start();
        const checksum = try runOp(op, n, seed);
        var elapsed = timer.read();
        if (elapsed == 0) elapsed = 1;
        if (warm != checksum) {
            std.debug.print("warmup mismatch for {s}\n", .{op});
            std.process.exit(1);
        }
        if (checksum < 0 or checksum >= MOD) {
            std.debug.print("checksum out of range for {s}\n", .{op});
            std.process.exit(1);
        }
        try output.writer().print("{s} {d} {d} {d} {d}\n", .{ op, n, seed, checksum, elapsed });
    }
    const stdout = std.io.getStdOut().writer();
    try stdout.writeAll(output.items);
}
