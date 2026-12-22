#include "gc.hpp"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

using nevaarize::GarbageCollector;
using nevaarize::RootHandle;
using nevaarize::RootSet;

namespace {

int checks = 0;
int failures = 0;

void check(bool condition, const char* label) {
    checks++;
    if (!condition) {
        failures++;
        std::printf("[FAIL] %s\n", label);
    }
}

constexpr uint32_t kStringMagic = 0x4E455641;
constexpr uint32_t kArrayMagic = 0x41525259;
constexpr uint32_t kMapMagic = 0x4D415053;
constexpr uint32_t kStructMagic = 0x53545255;

void initString(void* payload) {
    uint8_t* p = static_cast<uint8_t*>(payload);
    std::memset(p, 0, 32);
    uint32_t magic = kStringMagic;
    std::memcpy(p, &magic, sizeof(magic));
    int64_t len = 4;
    std::memcpy(p + 16, &len, sizeof(len));
    std::memcpy(p + 24, "test", 4);
}

void* makeString(GarbageCollector& gc) {
    void* payload = gc.allocate(40);
    if (payload) initString(payload);
    return payload;
}

void* stringData(void* payload) {
    return static_cast<uint8_t*>(payload) + 24;
}

void testRootHandleLifetime() {
    GarbageCollector gc;
    void* payload = makeString(gc);
    check(payload != nullptr, "root handle allocation");
    RootHandle root(gc, payload);
    gc.collectYoung();
    check(gc.getLiveObjects() == 1, "explicit root keeps object alive");
    root.set(nullptr);
    gc.collectFull();
    check(gc.getLiveObjects() == 0, "cleared explicit root allows reclamation");
    std::string error;
    check(gc.verifyInvariants(error), "root handle invariants");
}

void testRootSetLifetime() {
    GarbageCollector gc;
    void* payload = makeString(gc);
    RootSet roots(gc);
    size_t slot = roots.add(payload);
    gc.collectYoung();
    check(gc.getLiveObjects() == 1, "root set keeps object alive");
    roots.set(slot, nullptr);
    gc.collectFull();
    check(gc.getLiveObjects() == 0, "root set clear allows reclamation");
    std::string error;
    check(gc.verifyInvariants(error), "root set invariants");
}

void testTypedArrayTracing() {
    GarbageCollector gc;
    uint8_t* arrPayload = static_cast<uint8_t*>(gc.allocate(60));
    check(arrPayload != nullptr, "array allocation");
    std::memset(arrPayload, 0, 60);
    uint32_t magic = kArrayMagic;
    uint32_t elemType = 255;
    int64_t capacity = 4;
    int64_t size = 2;
    std::memcpy(arrPayload, &magic, 4);
    std::memcpy(arrPayload + 4, &elemType, 4);
    std::memcpy(arrPayload + 8, &capacity, 8);
    std::memcpy(arrPayload + 16, &size, 8);

    void* child = makeString(gc);
    uint8_t* data = arrPayload + 24;
    uint8_t* tags = data + capacity * 8;
    int64_t childPtr = reinterpret_cast<int64_t>(stringData(child));
    std::memcpy(data, &childPtr, 8);
    tags[0] = 4;
    int64_t disguisedInt = childPtr;
    std::memcpy(data + 8, &disguisedInt, 8);
    tags[1] = 0;

    RootHandle arrRoot(gc, data);
    gc.collectYoung();
    check(gc.getLiveObjects() == 2, "typed array root retains referenced string");

    tags[0] = 0;
    gc.collectFull();
    check(gc.getLiveObjects() == 1, "typed array ignores int slot with pointer-shaped bits");
    std::string error;
    check(gc.verifyInvariants(error), "array tracing invariants");
}

void testTypedMapTracing() {
    GarbageCollector gc;
    uint8_t* mapPayload = static_cast<uint8_t*>(gc.allocate(216));
    check(mapPayload != nullptr, "map allocation");
    std::memset(mapPayload, 0, 216);
    uint32_t magic = kMapMagic;
    int64_t capacity = 8;
    int64_t size = 1;
    std::memcpy(mapPayload, &magic, 4);
    std::memcpy(mapPayload + 8, &capacity, 8);
    std::memcpy(mapPayload + 16, &size, 8);

    void* child = makeString(gc);
    uint8_t* entry = mapPayload + 24;
    int64_t key = reinterpret_cast<int64_t>(stringData(child));
    int64_t value = 7;
    std::memcpy(entry, &key, 8);
    std::memcpy(entry + 8, &value, 8);
    entry[16] = 1;
    entry[17] = 4;
    entry[18] = 0;

    RootHandle mapRoot(gc, mapPayload + 24);
    gc.collectYoung();
    check(gc.getLiveObjects() == 2, "typed map root retains string key");

    entry[17] = 0;
    gc.collectFull();
    check(gc.getLiveObjects() == 1, "typed map ignores non-reference key tag");
    std::string error;
    check(gc.verifyInvariants(error), "map tracing invariants");
}

void testForwardedMapTracing() {
    GarbageCollector gc;
    uint8_t* oldPayload = static_cast<uint8_t*>(gc.allocate(216));
    uint8_t* newPayload = static_cast<uint8_t*>(gc.allocate(216));
    check(oldPayload != nullptr && newPayload != nullptr, "forwarded map allocations");
    std::memset(oldPayload, 0, 216);
    std::memset(newPayload, 0, 216);
    uint32_t magic = kMapMagic;
    int64_t capacity = 8;
    int64_t oldSize = -1;
    int64_t newSize = 1;
    std::memcpy(oldPayload, &magic, 4);
    std::memcpy(oldPayload + 8, &capacity, 8);
    std::memcpy(oldPayload + 16, &oldSize, 8);
    std::memcpy(newPayload, &magic, 4);
    std::memcpy(newPayload + 8, &capacity, 8);
    std::memcpy(newPayload + 16, &newSize, 8);

    void* child = makeString(gc);
    uint8_t* newEntry = newPayload + 24;
    int64_t childPtr = reinterpret_cast<int64_t>(stringData(child));
    std::memcpy(newEntry, &childPtr, 8);
    newEntry[16] = 1;
    newEntry[17] = 4;
    newEntry[18] = 0;
    int64_t forwardedPtr = reinterpret_cast<int64_t>(newPayload + 24);
    std::memcpy(oldPayload + 24, &forwardedPtr, 8);

    RootHandle oldRoot(gc, oldPayload + 24);
    gc.collectYoung();
    check(gc.getLiveObjects() == 3, "forwarded map root retains replacement map and children");
    oldRoot.set(nullptr);
    gc.collectFull();
    check(gc.getLiveObjects() == 0, "forwarded map chain is reclaimed after alias root clears");
    std::string error;
    check(gc.verifyInvariants(error), "forwarded map tracing invariants");
}

void testPreciseFrameAndRegisterRoots() {
    GarbageCollector gc;

    void* payload = makeString(gc);
    alignas(16) uint8_t frame[32] = {};
    check(payload != nullptr, "precise frame test allocation");
    std::memcpy(frame, &payload, sizeof(void*));
    gc.pushPreciseFrame(frame + sizeof(frame), sizeof(frame));
    check(gc.getPreciseFrameDepth() == 1, "precise frame depth tracks push");
    gc.collectYoung();
    check(gc.getLiveObjects() == 1, "precise frame map marks value slot");
    std::memset(frame, 0, sizeof(frame));
    gc.collectFull();
    check(gc.getLiveObjects() == 0, "cleared precise frame slot allows reclamation");
    gc.popPreciseFrame(frame + sizeof(frame));
    check(gc.getPreciseFrameDepth() == 0, "precise frame depth tracks pop");

    payload = makeString(gc);
    uintptr_t registers[15] = {};
    registers[3] = reinterpret_cast<uintptr_t>(payload);
    gc.collectWithPreciseRoots(true, registers, 15);
    check(gc.getLiveObjects() == 1, "safepoint register snapshot marks live pointer");
    registers[3] = 0;
    gc.collectWithPreciseRoots(true, registers, 15);
    check(gc.getLiveObjects() == 0, "cleared register snapshot allows reclamation");

    payload = makeString(gc);
    nevaarize::nvaGcRuntimeGuardDepth = 1;
    gc.collectYoung();
    check(gc.getLiveObjects() == 1, "collection is deferred during runtime helper call");
    nevaarize::nvaGcRuntimeGuardDepth = 0;
    gc.collectFull();
    check(gc.getLiveObjects() == 0, "collection resumes after runtime helper call");

    std::string error;
    check(gc.verifyInvariants(error), "precise root invariants");
}

void testPreciseFrameUnwind() {
    GarbageCollector gc;
    void* outerPayload = makeString(gc);
    void* innerPayload = makeString(gc);
    alignas(16) uint8_t outerFrame[16] = {};
    alignas(16) uint8_t innerFrame[16] = {};
    std::memcpy(outerFrame, &outerPayload, sizeof(void*));
    std::memcpy(innerFrame, &innerPayload, sizeof(void*));
    void* outerRbp = outerFrame + sizeof(outerFrame);
    void* innerRbp = innerFrame + sizeof(innerFrame);
    gc.pushPreciseFrame(outerRbp, sizeof(outerFrame));
    gc.pushPreciseFrame(innerRbp, sizeof(innerFrame));
    check(gc.getPreciseFrameDepth() == 2, "nested precise frames registered");
    gc.unwindPreciseFramesTo(outerRbp);
    check(gc.getPreciseFrameDepth() == 1, "exception unwind removes inner frame only");
    gc.collectYoung();
    check(gc.getLiveObjects() == 1, "unwound inner frame roots are no longer marked");
    std::memset(outerFrame, 0, sizeof(outerFrame));
    gc.resetPreciseFrames();
    gc.collectFull();
    check(gc.getLiveObjects() == 0, "reset precise frames clears remaining roots");
    std::string error;
    check(gc.verifyInvariants(error), "frame unwind invariants");
}

void testNoConservativeStackRetention() {
    GarbageCollector gc;
    void* payload = makeString(gc);
    volatile void* stackOnlyPointer = payload;
    check(payload != nullptr && stackOnlyPointer != nullptr, "stack-held allocation created");
    gc.collectYoung();
    check(gc.getLiveObjects() == 0, "unregistered stack pointer is not a GC root");
    std::string error;
    check(gc.verifyInvariants(error), "no-conservative-stack invariants");
}

void testTypedStructTracing() {
    GarbageCollector gc;
    uint8_t* structPayload = static_cast<uint8_t*>(gc.allocate(32));
    check(structPayload != nullptr, "struct allocation");
    std::memset(structPayload, 0, 32);
    uint32_t magic = kStructMagic;
    uint32_t numFields = 1;
    std::memcpy(structPayload, &magic, 4);
    std::memcpy(structPayload + 4, &numFields, 4);

    void* child = makeString(gc);
    int64_t fieldValue = reinterpret_cast<int64_t>(stringData(child));
    int64_t fieldType = 4;
    std::memcpy(structPayload + 16, &fieldValue, 8);
    std::memcpy(structPayload + 24, &fieldType, 8);

    RootHandle structRoot(gc, structPayload + 16);
    gc.collectYoung();
    check(gc.getLiveObjects() == 2, "typed struct root retains reference field");

    fieldType = 0;
    std::memcpy(structPayload + 24, &fieldType, 8);
    gc.collectFull();
    check(gc.getLiveObjects() == 1, "typed struct ignores non-reference field tag");
    std::string error;
    check(gc.verifyInvariants(error), "struct tracing invariants");
}


void testGenerationalPromotion() {
    GarbageCollector gc;
    void* payload = makeString(gc);
    RootHandle root(gc, payload);
    gc.collectYoung();
    check(gc.getLiveObjects() == 1, "minor collection retains rooted young object");
    gc.collectYoung();
    check(gc.getLiveObjects() == 1, "second minor collection promotes aged survivor");
    root.set(nullptr);
    gc.collectYoung();
    check(gc.getLiveObjects() == 1, "promoted old object is not swept by minor collection");
    gc.collectFull();
    check(gc.getLiveObjects() == 0, "full collection reclaims unreachable old object");
    std::string error;
    check(gc.verifyInvariants(error), "generational promotion invariants");
}

} // namespace

int main() {
    testRootHandleLifetime();
    testRootSetLifetime();
    testTypedArrayTracing();
    testTypedMapTracing();
    testForwardedMapTracing();
    testPreciseFrameAndRegisterRoots();
    testPreciseFrameUnwind();
    testNoConservativeStackRetention();
    testTypedStructTracing();
    testGenerationalPromotion();
    if (failures == 0) {
        std::printf("[PASS] gc invariants: %d/%d checks\n", checks, checks);
        return 0;
    }
    std::printf("[FAIL] gc invariants: %d/%d checks failed\n", failures, checks);
    return 1;
}
