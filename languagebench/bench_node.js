function printHeader() {
    console.log("  -------------------------------------------------------------");
    console.log("  Benchmark       |     Performance     | Time");
    console.log("  -------------------------------------------------------------");
}

function printResult(name, ops, sec) {
    // Basic padding implementation since native padding is complex across versions
    const padName = name.padEnd(15);
    const opsStr = ops.toFixed(2).replace(/\B(?=(\d{3})+(?!\d))/g, ",");
    const padOps = opsStr.padStart(15) + " OPS/sec";
    console.log(`  ${padName} | ${padOps} | ${sec.toFixed(4)}s`);
}

function benchInt() {
    const limit = 1000000000;
    const start = process.hrtime.bigint();
    let acc = 0;
    for (let i = 0; i < limit; i++) {
        acc += i & 65535;
    }
    const end = process.hrtime.bigint();
    if (acc !== 32767142566656) {
        console.error("  [FAIL] verify intAdd expected=32767142566656 actual=" + acc);
        process.exit(1);
    }
    console.log("  [PASS] verify intAdd = " + acc);
    const sec = Number(end - start) / 1e9;
    const ops = limit / sec;
    printResult("Integer Add", ops, sec);
}

function benchDouble() {
    const limit = 100000000;
    let val = 0.0;
    const start = process.hrtime.bigint();
    for (let i = 0; i < limit; i++) {
        val += 1.1;
    }
    const end = process.hrtime.bigint();
    if (!(val > 109999000.0 && val < 110001000.0)) {
        console.error("  [FAIL] verify doubleArith actual=" + val);
        process.exit(1);
    }
    console.log("  [PASS] verify doubleArith");
    const sec = Number(end - start) / 1e9;
    const ops = limit / sec;
    printResult("Double Arith", ops, sec);
}

function benchString() {
    const limit = 500000;
    const start = process.hrtime.bigint();
    let s = "";
    let i = 0;
    while (i < limit) {
        s += "a";
        i++;
    }
    const end = process.hrtime.bigint();
    if (s.length !== 500000) {
        console.error("  [FAIL] verify stringConcat length=" + s.length);
        process.exit(1);
    }
    console.log("  [PASS] verify stringConcat = " + s.length);
    const sec = Number(end - start) / 1e9;
    const ops = limit / sec;
    printResult("String Concat", ops, sec);
}

function benchArray() {
    const limit = 1000000;
    const arr = [];
    const start = process.hrtime.bigint();
    let i = 0;
    while (i < limit) {
        arr.push(i);
        i++;
    }
    const end = process.hrtime.bigint();
    if (arr.length !== 1000000 || arr[999999] !== 999999) {
        console.error("  [FAIL] verify arrayPush length=" + arr.length);
        process.exit(1);
    }
    console.log("  [PASS] verify arrayPush = " + arr.length);
    const sec = Number(end - start) / 1e9;
    const ops = limit / sec;
    printResult("Array Push", ops, sec);
}

function benchStruct() {
    const limit = 50000000;
    const o = { val: 0 };
    let total = 0;
    const start = process.hrtime.bigint();
    for (let i = 0; i < limit; i++) {
        o.val = i;
        total += o.val;
    }
    const end = process.hrtime.bigint();
    if (total !== 1249999975000000 || o.val !== 49999999) {
        console.error("  [FAIL] verify structAccess total=" + total + " field=" + o.val);
        process.exit(1);
    }
    console.log("  [PASS] verify structAccess = " + total);
    const sec = Number(end - start) / 1e9;
    const ops = limit / sec;
    printResult("Struct Access", ops, sec);
}

console.log(">>> Node.js Benchmark Suite <<<");
printHeader();
benchInt();
benchDouble();
benchString();
benchArray();
benchStruct();
console.log("  -------------------------------------------------------------");
console.log("");
