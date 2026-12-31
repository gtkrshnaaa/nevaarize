# Nevaarize Formal Language Specification: Grammar & Syntax

## 1. Overview

Nevaarize is a dynamically typed, type-tagged, native JIT-compiled programming language targeting Linux x86-64 architectures. The syntax is designed for high-performance numerical computing, tensor and neural network modeling, concurrent asynchronous workflows, and native system integration without external dependencies.

## 2. Lexical Conventions

### 2.1 Identifiers & The No-Underscore Policy
Nevaarize enforces a strict naming convention at the lexer and parser levels:
- **No-Underscore Policy**: Underscores (`_`) are strictly forbidden in all identifier names (variables, functions, structs, parameters, and aliases). Using an underscore triggers a lexical diagnostic error.
- **Variables & Functions**: Must use `camelCase` (starting with a lowercase ASCII letter).
- **Struct Types**: Must use `PascalCase` (starting with an uppercase ASCII letter).
- **Module Aliases**: Short lowercase alphanumeric identifiers.

### 2.2 Keywords
The following 24 keywords are reserved:

```
async       await       function    return
if          elif        else        for         while
break       continue    in          struct      import
as          stdlib      true        false       and
or          try         catch       throw       finally
```

`function` denotes a function declaration.

### 2.3 Comments
- Single-line comments begin with `//` and extend to the end of the line.
- Block comments are reserved for future specifications.

### 2.4 Statement Terminators
Statements may be terminated by either:
- A newline character (`\n`)
- A semicolon (`;`)
- A closing brace (`}`) for block structures

Consecutive newlines and semicolons are treated as insignificant whitespace separators. `return`, `throw`, and `import` statements also require a terminator; trailing tokens on the same statement are rejected.

### 2.5 String Literals
String literals are delimited by double quotes and may span only a single line. The following escape sequences are valid:

```
\n  \t  \r  \\  \"  \'  \0
```

Unknown escape sequences, a raw newline or raw control character inside a single-line string, a newline immediately after a backslash, and a trailing backslash at end of file are lexical errors. Non-printable bytes in diagnostics are rendered as `byte 0xHH` or `\xHH` escapes so messages remain UTF-8 safe.

Multiline triple-quoted strings match Python semantics with zero breaking changes to single-line literals:
- `"""..."""`: allows raw newlines, single `"`, and `""` without escaping while processing the standard Nevaarize escape sequences (`\n`, `\t`, `\r`, `\\`, `\"`, `\'`, `\0`). Leading newlines after the opening `"""` are preserved.
- `r"""..."""`: raw multiline string; backslashes are kept verbatim (ideal for regex patterns, `stdlib edit` code blocks, and raw templates). Unterminated `"""` / `r"""` literals fail with a lexical diagnostic error.

### 2.6 Numeric Literals
Integer literals consist of decimal digits or hexadecimal literals prefixed with `0x` / `0X` (e.g., `0x7F`, `0xDEADBEEF`). Hexadecimal literals require at least one hex digit (`0-9`, `a-f`, `A-F`) and must fit in a 64-bit unsigned range. Floating-point literals require digits after the decimal point and a complete exponent when `e` or `E` is present, such as `1.5`, `1e3`, or `2.5E-1`. Malformed forms such as `0x`, `1.`, `1e`, `1e+`, and numeric literals with alphabetic suffixes are rejected.

## 3. Operator Precedence & Associativity

Operators are listed below from lowest to highest precedence:

| Precedence | Operators | Description | Associativity |
|:---|:---|:---|:---|
| 1 | `?:` | Ternary conditional (`cond ? a : b`) | Right-to-left |
| 2 | `or`, `\|\|` | Logical OR | Left-to-right |
| 3 | `and`, `&&` | Logical AND | Left-to-right |
| 4 | `\|` | Bitwise OR | Left-to-right |
| 5 | `^` | Bitwise XOR | Left-to-right |
| 6 | `&` | Bitwise AND | Left-to-right |
| 7 | `==`, `!=` | Equality and Inequality | Left-to-right |
| 8 | `<`, `<=`, `>`, `>=`, `in`, `not in` | Relational Comparisons (chained allowed) & Membership | Left-to-right |
| 9 | `<<`, `>>` | Shift | Left-to-right |
| 10 | `+`, `-` | Addition and Subtraction | Left-to-right |
| 11 | `*`, `/`, `%` | Multiplication, Division, Modulo | Left-to-right |
| 12 | `-`, `!`, `~` | Unary Negation, Logical NOT, Bitwise NOT | Right-to-left |
| 13 | `.`, `()`, `[]`, `[a:b]` | Member Access, Call, Index (incl. negative), Slice | Left-to-right |

Additional G018 ergonomics (zero breaking changes):
- Single-quoted and triple single-quoted strings (`'...'`, `'''...'''`), raw (`r"..."`, `r'...'`, `r"""..."""`, `r'''...'''`), and interpolated f-strings (`f"..."`, `f'...'`, `f"""..."""`, `f'''...'''` with `{{`/`}}` escapes).
- Compound assignments: `+=`, `-=`, `*=`, `/=`, `%=`.
- Default parameter values: `function f(a: int, b: int = 10): int`.
- Array/map destructuring: `[a, b] = arr`, `{k, v} = m`.
- Spread operator: `[...a, ...b]`, `{...m1, ...m2}`.
- Map safe lookup: `m.get(key, default)`.
- Builtin `stdinLines()` and arrow lambdas (`x => expr`, `(a, b) => expr`) with `arr.map(fn)` / `arr.filter(fn)`.

## 4. Statements & Declarations

### 4.1 Variable Assignments
Variables are declared upon their first assignment. The type of a variable is dynamically inferred and tracked:

```nva
x = 10
learningRate = 0.001
name = "nevaarize"
active = true
```

### 4.2 Function Declarations
Functions are first-class constructs declared using `function`:

```nva
function calculateLoss(prediction, target) {
    diff = prediction - target
    return diff * diff
}
```

Parameters are comma-separated identifiers enclosed in parentheses. Duplicate parameter names are rejected. A function body is a mandatory braced block `{ ... }`. `return` is valid only inside a function body.

### 4.3 Control Flow

#### If / Elif / Else
Conditional branches require parentheses around test expressions:

```nva
if (score >= 90) {
    grade = "A"
} elif (score >= 80) {
    grade = "B"
} else {
    grade = "C"
}
```

#### While Loop
```nva
count = 0
while (count < 10) {
    count = count + 1
}
```

#### For Loop with Range
Bounded numeric iteration is executed via `for (variable in Range(start, end))`:

```nva
for (i in Range(0, 100)) {
    sum = sum + i
}
```

### 4.4 Exception Handling
Exceptions can be thrown with any primitive or object value and handled via `try / catch / finally`:

```nva
try {
    if (divisor == 0) {
        throw "DivisionByZeroError"
    }
    result = value / divisor
} catch (err) {
    print("Caught error:", err)
} finally {
    cleanupResources()
}
```

### 4.5 Module Imports
Standard libraries and local source files are imported via:

```nva
import stdlib math as m
import stdlib ai as nn
import "models/classifier.nva" as cls
```

Local imports are resolved strictly relative to the source directory of the importing file. The static validator loads imported files recursively, validates their lexical, syntax, and semantic diagnostics, and exposes their exported functions, structs, and aliases. Built-in globals are `print`, `write`, `len`, `type`, `int`, `float`, `str`, and `Range`. Known standard library modules are `ai`, `async`, `baremetal`, `buffer`, `claw`, `crypto`, `csv`, `harness`, `http`, `io`, `json`, `math`, `net`, `orchestrator`, `regex`, `simd`, `string`, `sync`, `system`, and `time`; module calls and members are checked case-insensitively against the runtime method registry.

### 4.6 Struct Declarations
Struct fields are separated by commas, newlines, or semicolons:

```nva
struct Point {
    x,
    y
}
```

Fields on the same line require a comma or semicolon separator (`struct Pair { left, right }`). Duplicate field names are rejected, and trailing separators are allowed.

## 5. Optional Static Typed Mode (G005)

Starting in G005, Nevaarize supports additive, opt-in lowercase type annotations in dedicated type positions without adding keywords or altering legacy dynamic parse trees and semantics:

```text
Binding      := IDENT (":" Type)? "=" Expr
Param        := IDENT (":" Type)?
FunctionDecl := ["async"] "function" IDENT "(" ParamList? ")" (":" Type)? Block
Field        := IDENT ":" Type
Type         := "int" | "float" | "bool" | "string" | "any"
              | "array" "<" Type ">"
              | "map" "<" Type "," Type ">"
              | "task" "<" Type ">"
              | "(" TypeList? ")" "->" Type
              | TypeName
```

Rules:
- Type names (`int`, `float`, `bool`, `string`, `any`, `array`, `map`, `task`) are contextual and recognized only in type positions.
- Nested generic closing angles such as `array<array<int>>` and `map<string, array<int>>` split `>>` in type position without changing the lexer.
- Untyped declarations remain dynamic by default.
- Adding any annotation to a function requires every parameter to carry a type (`any` marks intentional dynamic holes); the return type may be annotated or inferred when all return paths agree.
- Adding any annotation to a struct requires every field to carry a type (`any` marks dynamic fields).
- Empty collection literals (`[]`, `{}`) require annotation context in typed bindings, returns, or arguments.
- User-defined generic types (`Box<int>`) and nullable suffixes (`T?`) are outside the G005 contract.
