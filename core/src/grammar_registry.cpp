/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * GrammarRegistry.cpp - Built-in, stdlib module, and method metadata for the static validator.
 */

#include "grammar.hpp"
#include "ascii_ctype.hpp"
#include <algorithm>
#include <cctype>

namespace nevaarize {

namespace {

std::string toLowerAscii(const std::string& value) {
    std::string lowered = value;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
    return lowered;
}

const std::unordered_set<std::string>& knownStdlibModuleSet() {
    static const std::unordered_set<std::string> modules = {
        "ai", "baremetal", "buffer", "claw", "codegen", "crypto", "csv", "edit", "harness", "http",
        "io", "json", "lock", "math", "net", "orchestrator", "regex", "simd", "string",
        "system", "task", "time", "websocket"
    };
    return modules;
}

} // namespace

bool isKnownStdlibModuleName(const std::string& module) {
    return knownStdlibModuleSet().count(module) > 0;
}

void GrammarChecker::initBuiltins() {
    // Global functions available without an import.
    builtinFunctions = {
        "print", "write", "len", "type", "int", "float", "str", "Range", "ok", "err"
    };

    // All stdlib modules wired into the JIT and reference evaluator.
    knownStdlibModules = knownStdlibModuleSet();

    auto addMethods = [&](const std::string& module, std::initializer_list<const char*> names) {
        auto& methods = stdlibMethods[module];
        for (const char* name : names) {
            methods.insert(toLowerAscii(name));
        }
    };

    addMethods("simd", {
        "detect", "level", "add", "vectoradd", "sub", "vectorsub", "mul",
        "vectormul", "dot", "vectordot", "sum", "vectorsum", "min", "max",
        "scale", "vectorscale", "sumloop"
    });
    addMethods("math", {
        "abs", "sqrt", "pow", "floor", "ceil", "round", "sin", "cos", "tan",
        "asin", "acos", "atan", "atan2", "log", "log10", "exp", "min", "max",
        "random", "randomint", "seed",
        "pi", "tau", "e", "ln2", "ln10", "sqrt2", "inf", "nan", "eps",
        "log2", "exp2", "expm1", "log1p", "cbrt", "hypot", "fma", "trunc",
        "sign", "clamp", "lerp", "copysign", "isnan", "isinf", "isfinite",
        "sinh", "cosh", "tanh", "asinh", "acosh", "atanh",
        "erf", "erfc", "gamma", "lgamma", "beta",
        "gcd", "lcm", "modpow", "modinv", "isprime", "nextprime",
        "factorial", "perm", "comb", "popcnt", "clz", "ctz",
        "sum", "mean", "variance", "stddev", "median", "quantile",
        "covariance", "correlation",
        "dot", "norm", "normalize", "cross", "matmul", "mattranspose", "det", "solve",
        "integrate", "diff", "root", "fft", "ifft"
    });
    addMethods("time", {
        "nanos", "nano", "micros", "millis", "timestamp", "clock", "sleep",
        "format", "parseiso8601", "formatiso8601", "year", "month", "day",
        "hour", "minute", "second"
    });
    addMethods("io", {
        "print", "println", "write", "input", "readline", "readstdin", "readfile",
        "writefile", "appendfile", "fileexists", "writefileatomic"
    });
    addMethods("ai", {
        "zeros", "ones", "full", "randn", "randu", "add", "sub", "mul", "div",
        "scale", "sum", "mean", "max", "min", "argmax", "argmin", "dot",
        "matmul", "transpose", "relu", "leakyrelu", "sigmoid", "tanh", "softmax",
        "gelu", "silu", "mseloss", "l1loss", "bceloss", "crossentropyloss",
        "huberloss", "linear", "dropout", "layernorm", "embedding", "sgdupdate",
        "adamupdate", "clipgradnorm", "xavierinit", "heinit", "savemodel",
        "loadmodel", "getmodelinfo", "sequential", "train", "predict", "onehot",
        "shape", "flatten", "sampletoken", "numlayers", "layer", "topk",
        "mse", "l1", "bce", "crossentropy"
    });
    addMethods("http", {
        "server", "unixserver", "route", "use", "next", "listen", "listenasync",
        "serve", "stop", "port", "response", "request", "stats", "get", "post",
        "parse", "stringify", "streamstart", "streamwrite", "streamevent",
        "streamend", "cookieparse", "cookieserialize", "parsemultipart",
        "tlsconnect", "tlslisten", "tlsaccept", "tlsread", "tlswrite", "tlsclose",
        "tlsalpn", "tlslasterror", "h2get", "h2serve", "h2lasterror"
    });
    addMethods("csv", {
        "parsecsv", "parsecsvstring", "writecsv", "writefile", "savecsv"
    });
    addMethods("json", {
        "parsejson", "parsejsonstring", "stringify", "stringifycompact", "stringifypretty", "isvalid", "lasterror",
        "pointerget", "mergepatch", "scantoken", "tokenize", "streamcreate",
        "streamfree", "streamreset", "streamfeed", "streamfinish",
        "streamstatus", "streamtokencount", "streamerror", "streamvalue"
    });
    addMethods("claw", {
        "crawlfile", "crawlstring", "select", "savecsv", "savejson"
    });
    addMethods("string", {
        "touppercase", "tolowercase", "trim", "split", "replace", "substring",
        "contains", "indexof", "lastindexof", "count", "replacefirst", "replacelast", "startswith", "endswith", "length", "join",
        "repeat", "splitjoin", "format", "template", "bytelength", "charat", "charcodeat", "isvalidutf8",
        "codepointcount", "codepointat", "fromcodepoint", "viewroot",
        "viewslice", "viewlength", "viewbyteat", "viewtostring", "viewfree",
        "viewactivecount"
    });
    addMethods("buffer", {
        "create", "free", "clear", "reserve", "append", "appendint",
        "appendchar", "appendline", "appendspaces", "length", "capacity",
        "getbyte", "tostring", "activecount"
    });
    addMethods("crypto", {
        "randombytes", "sha256", "sha256hex", "sha512", "sha512hex",
        "hmacsha256", "hmacsha256hex", "hmacsha512", "hmacsha512hex",
        "pbkdf2hmacsha256", "pbkdf2hmacsha256hex", "pbkdf2hmacsha512",
        "pbkdf2hmacsha512hex", "hkdfsha256", "constanttimeequal",
        "chacha20poly1305encrypt", "chacha20poly1305decrypt",
        "hexencode", "hexdecode", "base64encode", "base64decode",
        "base64urlencode", "base64urldecode", "x25519public", "x25519shared",
        "p256public", "p256sign", "p256verify", "ed25519public", "ed25519sign",
        "ed25519verify", "x509verify"
    });
    addMethods("harness", {
        "readline", "eof", "lastlinetruncated", "writeline", "write", "flush",
        "log", "logevent", "metricadd", "metricset", "metricget", "metricrender",
        "metricreset", "tracestart", "traceend", "traceparent", "tracecurrent",
        "tracerender", "tracereset", "bytesread", "byteswritten", "linesread", "resetmetrics",
        "listenunix", "acceptunix", "closeunix", "env", "setcapabilities",
        "capabilities", "jobopen", "jobclose", "jobcancel", "jobiscancelled",
        "jobactivecount", "setmaxjobs", "sessionopen", "sessionclose",
        "sessionexists", "sessioncount", "runworker", "jobstoreinit",
        "jobstoresubmit", "jobstoreget", "jobstorelist", "jobstorecancel",
        "jobstorehealth", "storeopen", "storeclose", "storesync", "storecompact",
        "storestats", "storelasterror", "cacheset", "cacheget", "cachedelete",
        "sessionset", "sessionget", "sessiondelete", "queuepush", "queueclaim",
        "queuelastclaimid", "queueack", "queuenack"
    });
    addMethods("system", {
        "fileopen", "fileread", "filewrite", "fileseek", "fileclose",
        "fileflush", "filesize", "fileexists", "exists", "isdir", "isfile", "listdir",
        "mkdir", "mkdirall", "remove", "removeall", "rename", "copy", "move",
        "tempdir", "tempfile", "readlines", "writeatomic", "walk", "glob",
        "join", "dirname", "basename", "ext", "normalize", "abs",
        "cwd", "chdir", "args", "argv", "parseargs", "parsecommand", "formathelp",
        "env", "getenv", "setenv", "which",
        "pid", "waitsignal", "exit", "runprocess", "capture"
    });
    addMethods("baremetal", {
        "mmap", "munmap", "mprotect", "madvise", "memfdcreate", "regionsize",
        "mmapexec", "protectrx", "protectrw", "munmapexec",
        "callfn0", "callfn1", "callfn2", "callfn3", "callfn4",
        "readbyte", "writebyte", "readi32", "writei32", "readu32", "writeu32",
        "readu64", "writeu64", "readi64", "writei64", "readf32", "writef32",
        "readf64", "writef64", "zeroregion", "fillregion", "copyregion",
        "writebytes", "readbytes",
        "pagesize", "cpucount", "cpucacheline", "numanodes", "getaffinity",
        "setaffinity", "yieldcpu", "monotonicns", "monotonicrawns", "realtimens",
        "sleepns", "getrlimit", "setrlimit", "lasterrno", "errnoname",
        "eventfd", "eventfdwrite", "eventfdread", "timerfd", "timerfddrain",
        "signalfd", "epollcreate", "epollctl", "epollwait", "pipepair",
        "writefd", "readfd", "sendfile", "splice", "ftruncatefd", "lseekfd",
        "closefd", "activeregions", "activefds"
    });
    addMethods("net", {
        "tcplisten", "tcpconnect", "tcpaccept", "listen", "connect", "accept",
        "unixlisten", "unixconnect", "unixaccept", "send", "recv", "close",
        "localport", "settimeout", "udpbind", "udpsendto", "udprecvfrom"
    });
    addMethods("lock", {
        "mutexcreate", "mutexlock", "mutexunlock", "mutexfree", "mutexislocked",
        "semcreate", "semwait", "sempost", "semfree",
        "channelcreate", "channelsend", "channelrecv", "channeltryrecv",
        "channelclose", "channelfree", "channelsize",
        "cancelcreate", "cancel", "iscancelled", "isset", "cancelfree",
        "atomiccreate", "atomicadd", "atomicget", "atomicset", "atomiccas",
        "rwlockcreate", "rwlocklockread", "rwlocklockwrite", "rwlockunlockread",
        "rwlockunlockwrite", "rwlockfree", "rwlockislocked",
        "waitgroupcreate", "waitgroupadd", "waitgroupdone", "waitgroupwait",
        "waitgroupcount", "waitgroupfree"
    });
    addMethods("task", {
        "spawn", "await", "status", "istask", "free"
    });
    addMethods("edit", {
        "replaceexact", "replaceunique", "replacefirst", "replacelast",
        "replacenth", "replaceinrange", "replacebatch", "previewreplace",
        "replaceregex", "replacerange", "insertlines", "deleterange",
        "countlines", "findlines", "findregexlines", "readlines",
        "difftext", "difffile"
    });
    addMethods("codegen", {
        "languages", "haslanguage", "presets",
        "module", "class", "fn", "ifelse", "match", "loop", "trycatch",
        "html", "css", "project", "tree", "remove", "ephemeral", "sweep",
        "plan", "rollback", "inject", "crud"
    });
    addMethods("regex", {
        "isvalid", "ismatch", "fullmatch", "find", "findall", "split", "replaceall"
    });
    addMethods("orchestrator", {
        "create", "setcwd", "setenv", "setcapabilities", "settimeout",
        "setmaxoutputbytes", "setcanceltoken", "start", "status", "wait",
        "readstdout", "readstderr", "writestdin", "closestdin", "signal",
        "cancel", "close", "activecount", "health"
    });
    addMethods("websocket", {
        "client", "connect", "listen", "accept", "send", "sendbinary",
        "recv", "ping", "close", "closehandle", "lastopcode", "lasterror"
    });
}

bool GrammarChecker::isKnownStdlibModule(const std::string& module) const {
    return knownStdlibModules.count(module) > 0;
}

bool GrammarChecker::isKnownStdlibMethod(const std::string& module, const std::string& method) const {
    auto moduleIt = stdlibMethods.find(module);
    if (moduleIt == stdlibMethods.end()) return false;
    return moduleIt->second.count(toLowerAscii(method)) > 0;
}

std::vector<std::string> GrammarChecker::stdlibModuleNames() const {
    std::vector<std::string> names(knownStdlibModules.begin(), knownStdlibModules.end());
    std::sort(names.begin(), names.end());
    return names;
}

std::vector<std::string> GrammarChecker::stdlibMethodNames(const std::string& module) const {
    std::vector<std::string> names;
    auto it = stdlibMethods.find(module);
    if (it != stdlibMethods.end()) {
        names.assign(it->second.begin(), it->second.end());
        std::sort(names.begin(), names.end());
    }
    return names;
}

std::string GrammarChecker::knownStdlibModuleList() const {
    std::vector<std::string> names(knownStdlibModules.begin(), knownStdlibModules.end());
    std::sort(names.begin(), names.end());
    std::string out;
    for (size_t i = 0; i < names.size(); ++i) {
        if (i > 0) out += ", ";
        out += names[i];
    }
    return out;
}

} // namespace nevaarize
