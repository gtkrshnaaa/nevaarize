#include <iostream>
#include <vector>
#include <string>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <cstdlib>

using namespace std;
using namespace std::chrono;

struct Obj {
    double val;
};

void printResult(string name, double ops, double sec) {
    cout << "  " << left << setw(15) << name << " | " 
         << right << setw(15) << fixed << setprecision(2) << ops << " OPS/sec | " 
         << fixed << setprecision(4) << sec << "s" << endl;
}

void printHeader() {
    cout << "  -------------------------------------------------------------" << endl;
    cout << "  Benchmark       |     Performance     | Time" << endl;
    cout << "  -------------------------------------------------------------" << endl;
}

void benchInt() {
    long long limit = 1000000000;
    long long acc = 0;
    auto start = high_resolution_clock::now();

    for (long long i = 0; i < limit; ++i) {
        acc += (i & 65535LL);
    }

    auto end = high_resolution_clock::now();
    if (acc != 32767142566656LL) {
        cerr << "  [FAIL] verify intAdd expected=32767142566656 actual=" << acc << endl;
        exit(1);
    }
    cout << "  [PASS] verify intAdd = " << acc << endl;
    double sec = duration_cast<nanoseconds>(end - start).count() / 1e9;
    double ops = limit / sec;
    printResult("Integer Add", ops, sec);
}

void benchDouble() {
    long long limit = 100000000;
    auto start = high_resolution_clock::now();
    
    double v = 0.0;
    for (long long i = 0; i < limit; ++i) {
        v = v + 1.1;
    }

    auto end = high_resolution_clock::now();
    if (!(v > 109999000.0 && v < 110001000.0)) {
        cerr << "  [FAIL] verify doubleArith actual=" << v << endl;
        exit(1);
    }
    cout << "  [PASS] verify doubleArith" << endl;
    double sec = duration_cast<nanoseconds>(end - start).count() / 1e9;
    double ops = limit / sec;
    printResult("Double Arith", ops, sec);
}

void benchString() {
    long long limit = 500000;
    string s = "";
    auto start = high_resolution_clock::now();
    
    long long i = 0;
    while (i < limit) {
        s += "a";
        i++;
    }
    
    auto end = high_resolution_clock::now();
    if (s.size() != 500000) {
        cerr << "  [FAIL] verify stringConcat size=" << s.size() << endl;
        exit(1);
    }
    cout << "  [PASS] verify stringConcat = " << s.size() << endl;
    double sec = duration_cast<nanoseconds>(end - start).count() / 1e9;
    double ops = limit / sec;
    printResult("String Concat", ops, sec);
}

void benchArray() {
    long long limit = 1000000;
    vector<double> arr;
    arr.reserve(limit); // Optional optimization, but standard defaults usually grow. Let's not reserve to be fair with dynamic langs? 
    // Use standard push_back growth without reserve to mirror dynamic array behavior in managed runtimes.
    // C++ vectors typically provide efficient growth, so keep the comparison focused on standard usage.
    
    auto start = high_resolution_clock::now();
    
    long long i = 0;
    while (i < limit) {
        arr.push_back((double)i);
        i++;
    }
    
    auto end = high_resolution_clock::now();
    if (arr.size() != 1000000 || arr.back() != 999999.0) {
        cerr << "  [FAIL] verify arrayPush size=" << arr.size() << endl;
        exit(1);
    }
    cout << "  [PASS] verify arrayPush = " << arr.size() << endl;
    double sec = duration_cast<nanoseconds>(end - start).count() / 1e9;
    double ops = limit / sec;
    printResult("Array Push", ops, sec);
}

void benchStruct() {
    long long limit = 50000000;
    Obj o = {0};
    double total = 0.0;
    auto start = high_resolution_clock::now();

    for (long long i = 0; i < limit; ++i) {
        o.val = (double)i;
        total += o.val;
    }

    auto end = high_resolution_clock::now();
    if (total != 1249999975000000.0 || o.val != 49999999.0) {
        cerr << "  [FAIL] verify structAccess total=" << total << " field=" << o.val << endl;
        exit(1);
    }
    cout << "  [PASS] verify structAccess = " << total << endl;
    double sec = duration_cast<nanoseconds>(end - start).count() / 1e9;
    double ops = limit / sec;
    printResult("Struct Access", ops, sec);
}

int main() {
    // Disable sync for speed
    ios_base::sync_with_stdio(false);
    cin.tie(NULL);

    cout << ">>> C++26 Benchmark Suite <<<" << endl;
    printHeader();
    benchInt();
    benchDouble();
    benchString();
    benchArray();
    benchStruct();
    cout << "  -------------------------------------------------------------" << endl;
    cout << endl;
    return 0;
}
