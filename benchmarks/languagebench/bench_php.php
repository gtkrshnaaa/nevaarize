<?php

class Obj {
    public $val = 0;
}

function printHeader() {
    echo "  -------------------------------------------------------------\n";
    echo sprintf("  %-15s | %15s | %s\n", "Benchmark", "Performance", "Time");
    echo "  -------------------------------------------------------------\n";
}

function printResult($name, $ops, $sec) {
    echo sprintf("  %-15s | %15s OPS/sec | %.4fs\n", 
        $name, 
        number_format($ops, 2), 
        $sec
    );
}

function benchInt() {
    $limit = 1000000000;
    $acc = 0;
    $start = microtime(true);
    for ($i = 0; $i < $limit; $i++) {
        $acc += $i & 65535;
    }
    $end = microtime(true);
    if ($acc !== 32767142566656) {
        fwrite(STDERR, "  [FAIL] verify intAdd expected=32767142566656 actual=$acc\n");
        exit(1);
    }
    echo "  [PASS] verify intAdd = $acc\n";
    $sec = $end - $start;
    $ops = $limit / $sec;
    printResult("Integer Add", $ops, $sec);
}

function benchDouble() {
    $limit = 100000000;
    $val = 0.0;
    $start = microtime(true);
    for ($i = 0; $i < $limit; $i++) {
        $val += 1.1;
    }
    $end = microtime(true);
    if (!($val > 109999000.0 && $val < 110001000.0)) {
        fwrite(STDERR, "  [FAIL] verify doubleArith actual=$val\n");
        exit(1);
    }
    echo "  [PASS] verify doubleArith\n";
    $sec = $end - $start;
    $ops = $limit / $sec;
    printResult("Double Arith", $ops, $sec);
}

function benchString() {
    $limit = 500000;
    $start = microtime(true);
    $s = "";
    $i = 0;
    while ($i < $limit) {
        $s .= "a";
        $i++;
    }
    $end = microtime(true);
    if (strlen($s) !== 500000) {
        fwrite(STDERR, "  [FAIL] verify stringConcat len=" . strlen($s) . "\n");
        exit(1);
    }
    echo "  [PASS] verify stringConcat = " . strlen($s) . "\n";
    $sec = $end - $start;
    $ops = $limit / $sec;
    printResult("String Concat", $ops, $sec);
}

function benchArray() {
    $limit = 1000000;
    $arr = [];
    $start = microtime(true);
    $i = 0;
    while ($i < $limit) {
        $arr[] = $i;
        $i++;
    }
    $end = microtime(true);
    if (count($arr) !== 1000000 || $arr[999999] !== 999999) {
        fwrite(STDERR, "  [FAIL] verify arrayPush count=" . count($arr) . "\n");
        exit(1);
    }
    echo "  [PASS] verify arrayPush = " . count($arr) . "\n";
    $sec = $end - $start;
    $ops = $limit / $sec;
    printResult("Array Push", $ops, $sec);
}

function benchStruct() {
    $limit = 50000000;
    $o = new Obj();
    $total = 0;
    $start = microtime(true);
    for ($i = 0; $i < $limit; $i++) {
        $o->val = $i;
        $total += $o->val;
    }
    $end = microtime(true);
    if ($total !== 1249999975000000 || $o->val !== 49999999) {
        fwrite(STDERR, "  [FAIL] verify structAccess total=$total field={$o->val}\n");
        exit(1);
    }
    echo "  [PASS] verify structAccess = $total\n";
    $sec = $end - $start;
    $ops = $limit / $sec;
    printResult("Struct Access", $ops, $sec);
}

echo ">>> PHP 8 Benchmark Suite <<<\n";
printHeader();
benchInt();
benchDouble();
benchString();
benchArray();
benchStruct();
echo "  -------------------------------------------------------------\n";
echo "\n";
?>
