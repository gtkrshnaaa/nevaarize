public class BenchJava {
    static class Obj {
        public double val;
    }

    private static void printResult(String name, double ops, double sec) {
        System.out.printf("  %-15s | %15.2f OPS/sec | %.4fs%n", name, ops, sec);
    }
    
    private static void printHeader() {
         System.out.println("  -------------------------------------------------------------");
         System.out.printf("  %-15s | %15s | %s%n", "Benchmark", "Performance", "Time");
         System.out.println("  -------------------------------------------------------------");
    }

    public static void benchInt() {
        long limit = 1000000000;
        long acc = 0;
        long start = System.nanoTime();
        for (long i = 0; i < limit; i++) {
            acc += i & 65535L;
        }
        long end = System.nanoTime();
        if (acc != 32767142566656L) {
            System.err.println("  [FAIL] verify intAdd expected=32767142566656 actual=" + acc);
            System.exit(1);
        }
        System.out.println("  [PASS] verify intAdd = " + acc);
        double sec = (end - start) / 1e9;
        double ops = limit / sec;
        printResult("Integer Add", ops, sec);
    }

    public static void benchDouble() {
        long limit = 100000000;
        double val = 0.0;
        long start = System.nanoTime();
        for (long i = 0; i < limit; i++) {
            val += 1.1;
        }
        long end = System.nanoTime();
        if (!(val > 109999000.0 && val < 110001000.0)) {
            System.err.println("  [FAIL] verify doubleArith actual=" + val);
            System.exit(1);
        }
        System.out.println("  [PASS] verify doubleArith");
        double sec = (end - start) / 1e9;
        double ops = limit / sec;
        printResult("Double Arith", ops, sec);
    }

    public static void benchString() {
        long limit = 500000;
        String s = "";
        long start = System.nanoTime();
        long i = 0;
        while (i < limit) {
            s += "a";
            i++;
        }
        long end = System.nanoTime();
        if (s.length() != 500000) {
            System.err.println("  [FAIL] verify stringConcat len=" + s.length());
            System.exit(1);
        }
        System.out.println("  [PASS] verify stringConcat = " + s.length());
        double sec = (end - start) / 1e9;
        double ops = limit / sec;
        printResult("String Concat", ops, sec);
    }

    public static void benchArray() {
        int limit = 1000000;
        java.util.ArrayList<Double> arr = new java.util.ArrayList<>();
        long start = System.nanoTime();
        int i = 0;
        while (i < limit) {
            arr.add((double)i);
            i++;
        }
        long end = System.nanoTime();
        if (arr.size() != 1000000 || arr.get(999999) != 999999.0) {
            System.err.println("  [FAIL] verify arrayPush size=" + arr.size());
            System.exit(1);
        }
        System.out.println("  [PASS] verify arrayPush = " + arr.size());
        double sec = (end - start) / 1e9;
        double ops = limit / sec;
        printResult("Array Push", ops, sec);
    }

    public static void benchStruct() {
        long limit = 50000000;
        Obj o = new Obj();
        double total = 0.0;
        long start = System.nanoTime();
        for (long i = 0; i < limit; i++) {
            o.val = i;
            total += o.val;
        }
        long end = System.nanoTime();
        if (total != 1249999975000000.0 || o.val != 49999999.0) {
            System.err.println("  [FAIL] verify structAccess total=" + total + " field=" + o.val);
            System.exit(1);
        }
        System.out.println("  [PASS] verify structAccess = " + total);
        double sec = (end - start) / 1e9;
        double ops = limit / sec;
        printResult("Struct Access", ops, sec);
    }

    public static void main(String[] args) {
        System.out.println(">>> Java Benchmark Suite <<<");
        printHeader();
        benchInt();
        benchDouble();
        benchString();
        benchArray();
        benchStruct();
        System.out.println("  -------------------------------------------------------------");
        System.out.println("");
    }
}
