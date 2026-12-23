function printHeader()
    print("  -------------------------------------------------------------")
    print(string.format("  %-15s | %15s | %s", "Benchmark", "Performance", "Time"))
    print("  -------------------------------------------------------------")
end

-- Helper to format number with commas
function formatNum(num)
    local formatted = string.format("%.2f", num)
    local k
    while true do  
        formatted, k = string.gsub(formatted, "^(-?%d+)(%d%d%d)", '%1,%2')
        if (k==0) then
          break
        end
    end
    return formatted
end

function printResult(name, ops, sec)
    local opsStr = formatNum(ops)
    print(string.format("  %-15s | %15s OPS/sec | %.4fs", name, opsStr, sec))
end

function benchInt()
    local limit = 1000000000
    local acc = 0
    local start = os.clock()
    for i = 0, limit - 1 do
        acc = acc + (i % 65536)
    end
    local finish = os.clock()
    if acc ~= 32767142566656 then
        io.stderr:write(string.format("  [FAIL] verify intAdd expected=32767142566656 actual=%d\n", acc))
        os.exit(1)
    end
    print("  [PASS] verify intAdd = " .. tostring(acc))
    local sec = finish - start
    local ops = limit / sec
    printResult("Integer Add", ops, sec)
end

function benchDouble()
    local limit = 100000000
    local val = 0.0
    local start = os.clock()
    for i = 0, limit - 1 do
        val = val + 1.1
    end
    local finish = os.clock()
    if not (val > 109999000.0 and val < 110001000.0) then
        io.stderr:write("  [FAIL] verify doubleArith actual=" .. tostring(val) .. "\n")
        os.exit(1)
    end
    print("  [PASS] verify doubleArith")
    local sec = finish - start
    local ops = limit / sec
    printResult("Double Arith", ops, sec)
end

function benchString()
    local limit = 500000
    local start = os.clock()
    local s = ""
    local i = 0
    while i < limit do
        s = s .. "a"
        i = i + 1
    end
    local finish = os.clock()
    if #s ~= 500000 then
        io.stderr:write("  [FAIL] verify stringConcat len=" .. tostring(#s) .. "\n")
        os.exit(1)
    end
    print("  [PASS] verify stringConcat = " .. tostring(#s))
    local sec = finish - start
    local ops = limit / sec
    printResult("String Concat", ops, sec)
end

function benchArray()
    local limit = 1000000
    local arr = {}
    local start = os.clock()
    local i = 0
    while i < limit do
        arr[i] = i
        i = i + 1
    end
    local finish = os.clock()
    if arr[limit - 1] ~= limit - 1 then
        io.stderr:write("  [FAIL] verify arrayPush last=" .. tostring(arr[limit - 1]) .. "\n")
        os.exit(1)
    end
    print("  [PASS] verify arrayPush")
    local sec = finish - start
    local ops = limit / sec
    printResult("Array Push", ops, sec)
end

function benchStruct()
    local limit = 50000000
    local o = { val = 0 }
    local total = 0
    local start = os.clock()
    for i = 0, limit - 1 do
        o.val = i
        total = total + o.val
    end
    local finish = os.clock()
    if total ~= 1249999975000000 or o.val ~= 49999999 then
        io.stderr:write("  [FAIL] verify structAccess total=" .. tostring(total) .. " field=" .. tostring(o.val) .. "\n")
        os.exit(1)
    end
    print("  [PASS] verify structAccess = " .. tostring(total))
    local sec = finish - start
    local ops = limit / sec
    printResult("Struct Access", ops, sec)
end

print(">>> Lua Benchmark Suite <<<")
printHeader()
benchInt()
benchDouble()
benchString()
benchArray()
benchStruct()
print("  -------------------------------------------------------------")
print("")
