// Zig Benchmark Suite
// Comparable to C++/Nevaarize benchmarks

const std = @import("std");

fn benchInt() !void {
    const limit: i64 = 1_000_000_000;
    var timer = try std.time.Timer.start();
    
    var acc: i64 = 0;
    var i: i64 = 0;
    while (i < limit) : (i += 1) {
        acc += i & 65535;
    }

    const elapsed_ns = timer.read();
    if (acc != 32767142566656) {
        std.debug.print("  [FAIL] verify intAdd expected=32767142566656 actual={d}\n", .{acc});
        @panic("benchmark verification failed");
    }
    std.debug.print("  [PASS] verify intAdd = {d}\n", .{acc});
    const elapsed = @as(f64, @floatFromInt(elapsed_ns)) / 1_000_000_000.0;
    const ops = @as(f64, @floatFromInt(limit)) / elapsed;
    std.debug.print("  Integer Add     | {d:>15.2} OPS/sec | {d:.4}s\n", .{ ops, elapsed });
}

fn benchDouble() !void {
    const limit: i64 = 100_000_000;
    var timer = try std.time.Timer.start();
    
    var val: f64 = 0.0;
    var j: i64 = 0;
    while (j < limit) : (j += 1) {
        val += 1.1;
    }
    std.mem.doNotOptimizeAway(val);
    
    const elapsed_ns = timer.read();
    if (!(val > 109999000.0 and val < 110001000.0)) {
        std.debug.print("  [FAIL] verify doubleArith actual={d}\n", .{val});
        @panic("benchmark verification failed");
    }
    std.debug.print("  [PASS] verify doubleArith\n", .{});
    const elapsed = @as(f64, @floatFromInt(elapsed_ns)) / 1_000_000_000.0;
    const ops = @as(f64, @floatFromInt(limit)) / elapsed;
    std.debug.print("  Double Arith    | {d:>15.2} OPS/sec | {d:.4}s\n", .{ ops, elapsed });
}

fn benchString() !void {
    const limit: i64 = 500_000;
    const allocator = std.heap.page_allocator;
    var timer = try std.time.Timer.start();
    
    var list = std.ArrayList(u8).init(allocator);
    defer list.deinit();
    
    var i: i64 = 0;
    while (i < limit) : (i += 1) {
        try list.append('a');
    }
    if (list.items.len != 500000) {
        std.debug.print("  [FAIL] verify stringConcat len={d}\n", .{list.items.len});
        @panic("benchmark verification failed");
    }
    std.debug.print("  [PASS] verify stringConcat = {d}\n", .{list.items.len});

    const elapsed_ns = timer.read();
    const elapsed = @as(f64, @floatFromInt(elapsed_ns)) / 1_000_000_000.0;
    const ops = @as(f64, @floatFromInt(limit)) / elapsed;
    std.debug.print("  String Concat   | {d:>15.2} OPS/sec | {d:.4}s\n", .{ ops, elapsed });
}

fn benchArray() !void {
    const limit: i64 = 1_000_000;
    const allocator = std.heap.page_allocator;
    var timer = try std.time.Timer.start();
    
    var list = std.ArrayList(i64).init(allocator);
    defer list.deinit();
    
    var k: i64 = 0;
    while (k < limit) : (k += 1) {
        try list.append(k);
    }
    if (list.items.len != 1000000 or list.items[999999] != 999999) {
        std.debug.print("  [FAIL] verify arrayPush len={d}\n", .{list.items.len});
        @panic("benchmark verification failed");
    }
    std.debug.print("  [PASS] verify arrayPush = {d}\n", .{list.items.len});

    const elapsed_ns = timer.read();
    const elapsed = @as(f64, @floatFromInt(elapsed_ns)) / 1_000_000_000.0;
    const ops = @as(f64, @floatFromInt(limit)) / elapsed;
    std.debug.print("  Array Push      | {d:>15.2} OPS/sec | {d:.4}s\n", .{ ops, elapsed });
}

const Obj = struct {
    val: f64,
};

fn benchStruct() !void {
    const limit: i64 = 50_000_000;
    var timer = try std.time.Timer.start();
    
    var o = Obj{ .val = 0.0 };
    var total: f64 = 0.0;
    var i: i64 = 0;
    while (i < limit) : (i += 1) {
        o.val = @floatFromInt(i);
        total += o.val;
    }

    const elapsed_ns = timer.read();
    if (total != 1249999975000000.0 or o.val != 49999999.0) {
        std.debug.print("  [FAIL] verify structAccess total={d} field={d}\n", .{ total, o.val });
        @panic("benchmark verification failed");
    }
    std.debug.print("  [PASS] verify structAccess = {d}\n", .{total});
    const elapsed = @as(f64, @floatFromInt(elapsed_ns)) / 1_000_000_000.0;
    const ops = @as(f64, @floatFromInt(limit)) / elapsed;
    std.debug.print("  Struct Access   | {d:>15.2} OPS/sec | {d:.4}s\n", .{ ops, elapsed });
}

pub fn main() !void {
    std.debug.print(">>> Zig Benchmark Suite <<<\n", .{});
    std.debug.print("  -------------------------------------------------------------\n", .{});
    std.debug.print("  Benchmark       |     Performance | Time\n", .{});
    std.debug.print("  -------------------------------------------------------------\n", .{});
    try benchInt();
    try benchDouble();
    try benchString();
    try benchArray();
    try benchStruct();
    std.debug.print("  -------------------------------------------------------------\n", .{});
    std.debug.print("\n", .{});
}
