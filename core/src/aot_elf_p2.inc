    // -------------------------------------------------------------------------
    // Phase 2 Extensions: stdlib buffer, stdlib regex, sync.mutexIsLocked,
    //                     system.chdir, system.rename
    // BSS layout:
    //   0x2A00 = bufNextHandle (uint64_t)
    //   0x2A08 = bufActiveCount (uint64_t)
    //   0x2A10 = 64 x BufObj { uint8_t* ptr; int64_t len; int64_t cap; } (1536 bytes)
    // -------------------------------------------------------------------------

    // bufCreate(rdi=initCap) -> rax=handle (1..64)
    stubs.bufCreate = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC);                 // r12 = initCap
    code.emit8(0x49); code.emit8(0x83); code.emit8(0xFC); code.emit8(64);
    code.emit8(0x0F); code.emit8(0x83); size_t jBcCapOk = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0xBC); code.emit32(64);                  // min cap = 64
    code.patchRel32(jBcCapOk, code.offset());
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2A00ULL);
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xF0); code.emit8(0x49); code.emit8(0x0F); code.emit8(0xC1); code.emit8(0x03);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);                 // rax = h (1..64)
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xF8); code.emit8(64);
    code.emit8(0x0F); code.emit8(0x87); size_t jBcFull = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);                 // r13 = h
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);                 // rdi = cap
    code.emitRel32Call(stubs.allocBytes);
    // slot = 0x2A10 + (h - 1) * 24
    code.emit8(0x4D); code.emit8(0x8D); code.emit8(0x4D); code.emit8(static_cast<uint8_t>(-1)); // r9 = h - 1
    code.emit8(0x4D); code.emit8(0x6B); code.emit8(0xC9); code.emit8(24);
    code.emit8(0x49); code.emit8(0xBA); code.emit64(kElfBssAddr + 0x2A10ULL);
    code.emit8(0x4D); code.emit8(0x01); code.emit8(0xD1);                 // r9 = &slots[h-1]
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x01);                 // ptr = rax
    code.emit8(0x49); code.emit8(0xC7); code.emit8(0x41); code.emit8(8); code.emit32(0); // len = 0
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0x61); code.emit8(16); // cap = r12
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2A08ULL);
    code.emit8(0xF0); code.emit8(0x49); code.emit8(0xFF); code.emit8(0x03); // activeCount++
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0xE9); size_t jBcDone = code.offset(); code.emit32(0);
    code.patchRel32(jBcFull, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jBcDone, code.offset());
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    auto emitBufSlotPtr = [&](size_t& bad1, size_t& bad2) {
        code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);
        code.emit8(0x0F); code.emit8(0x8E); bad1 = code.offset(); code.emit32(0);
        code.emit8(0x48); code.emit8(0x83); code.emit8(0xFF); code.emit8(64);
        code.emit8(0x0F); code.emit8(0x87); bad2 = code.offset(); code.emit32(0);
        code.emit8(0x48); code.emit8(0x8D); code.emit8(0x47); code.emit8(static_cast<uint8_t>(-1));
        code.emit8(0x48); code.emit8(0x6B); code.emit8(0xC0); code.emit8(24);
        code.emit8(0x49); code.emit8(0xBA); code.emit64(kElfBssAddr + 0x2A10ULL);
        code.emit8(0x49); code.emit8(0x01); code.emit8(0xC2);             // r10 = &slots[h-1]
    };

    // bufFree(rdi=h) -> rax=1/0
    stubs.bufFree = code.offset();
    size_t bfB1, bfB2;
    emitBufSlotPtr(bfB1, bfB2);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x02);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x84); size_t jBfZero = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xC7); code.emit8(0x02); code.emit32(0);
    code.emit8(0x49); code.emit8(0xC7); code.emit8(0x42); code.emit8(8); code.emit32(0);
    code.emit8(0x49); code.emit8(0xC7); code.emit8(0x42); code.emit8(16); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2A08ULL);
    code.emit8(0xF0); code.emit8(0x49); code.emit8(0xFF); code.emit8(0x0B); // activeCount--
    code.emit8(0xB8); code.emit32(1); code.emit8(0xC3);
    code.patchRel32(bfB1, code.offset()); code.patchRel32(bfB2, code.offset()); code.patchRel32(jBfZero, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    // bufClear(rdi=h) -> rax=1/0
    stubs.bufClear = code.offset();
    size_t bclB1, bclB2;
    emitBufSlotPtr(bclB1, bclB2);
    code.emit8(0x49); code.emit8(0xC7); code.emit8(0x42); code.emit8(8); code.emit32(0);
    code.emit8(0xB8); code.emit32(1); code.emit8(0xC3);
    code.patchRel32(bclB1, code.offset()); code.patchRel32(bclB2, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    // bufLength(rdi=h) -> rax=len
    stubs.bufLength = code.offset();
    size_t blB1, blB2;
    emitBufSlotPtr(blB1, blB2);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x42); code.emit8(8);
    code.emit8(0xC3);
    code.patchRel32(blB1, code.offset()); code.patchRel32(blB2, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    // bufCapacity(rdi=h) -> rax=cap
    stubs.bufCapacity = code.offset();
    size_t bcapB1, bcapB2;
    emitBufSlotPtr(bcapB1, bcapB2);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x42); code.emit8(16);
    code.emit8(0xC3);
    code.patchRel32(bcapB1, code.offset()); code.patchRel32(bcapB2, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    // bufGetByte(rdi=h, rsi=idx) -> rax=byte (or -1)
    stubs.bufGetByte = code.offset();
    size_t bgB1, bgB2;
    emitBufSlotPtr(bgB1, bgB2);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xF6);
    code.emit8(0x0F); code.emit8(0x88); size_t jBgBad1 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x72); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x83); size_t jBgBad2 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x02);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x30);
    code.emit8(0xC3);
    code.patchRel32(bgB1, code.offset()); code.patchRel32(bgB2, code.offset());
    code.patchRel32(jBgBad1, code.offset()); code.patchRel32(jBgBad2, code.offset());
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0xC0); code.emit32(static_cast<uint32_t>(-1));
    code.emit8(0xC3);

    // bufReserve(rdi=h, rsi=newCap) -> rax=1/0
    stubs.bufReserve = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56);
    size_t brB1, brB2;
    emitBufSlotPtr(brB1, brB2);
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0xD4);                 // r12 = slot*
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5);                 // r13 = newCap
    code.emit8(0x4D); code.emit8(0x3B); code.emit8(0x6C); code.emit8(0x24); code.emit8(16);
    code.emit8(0x0F); code.emit8(0x86); size_t jBrOk = code.offset(); code.emit32(0);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6);                 // r14 = newPtr
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4C); code.emit8(0x24); code.emit8(8);
    code.emit8(0xF3); code.emit8(0xA4);                                   // rep movsb
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0x34); code.emit8(0x24); // slot->ptr = newPtr
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0x6C); code.emit8(0x24); code.emit8(16); // slot->cap = newCap
    code.patchRel32(jBrOk, code.offset());
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xE9); size_t jBrDone = code.offset(); code.emit32(0);
    code.patchRel32(brB1, code.offset()); code.patchRel32(brB2, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jBrDone, code.offset());
    code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // bufAppend(rdi=h, rsi=StrObj*) -> rax=1/0
    stubs.bufAppend = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(8);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC);                 // r12 = h
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5);                 // r13 = StrObj*
    size_t baB1, baB2;
    emitBufSlotPtr(baB1, baB2);
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0xD6);                 // r14 = slot*
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x7E); code.emit8(8);  // r15 = oldLen
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x5D); code.emit8(8);  // rbx = addLen
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x04); code.emit8(0x1F); // r8 = newLen
    code.emit8(0x4D); code.emit8(0x3B); code.emit8(0x46); code.emit8(16);
    code.emit8(0x0F); code.emit8(0x86); size_t jBaFit = code.offset(); code.emit32(0);
    // Grow cap = newLen * 2
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x4B); code.emit8(0x8D); code.emit8(0x34); code.emit8(0x00); // lea rsi, [r8 + r8] (REX.WXB)
    code.emitRel32Call(stubs.bufReserve);
    code.patchRel32(jBaFit, code.offset());
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x3E);                 // rdi = slot->ptr
    code.emit8(0x4C); code.emit8(0x01); code.emit8(0xFF);                 // rdi += oldLen
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x75); code.emit8(0);  // rsi = data->ptr
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xD9);                 // rcx = addLen
    code.emit8(0xF3); code.emit8(0xA4);                                   // rep movsb
    code.emit8(0x49); code.emit8(0x01); code.emit8(0x5E); code.emit8(8);  // slot->len += addLen
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xE9); size_t jBaDone = code.offset(); code.emit32(0);
    code.patchRel32(baB1, code.offset()); code.patchRel32(baB2, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jBaDone, code.offset());
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(8);
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // bufToString(rdi=h) -> rax=StrObj*
    stubs.bufToString = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    size_t btB1, btB2;
    emitBufSlotPtr(btB1, btB2);
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0xD4);                 // r12 = slot*
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x7C); code.emit8(0x24); code.emit8(8);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC7); code.emit8(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);                 // r13 = StrObj*
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x78); code.emit8(16);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x7D); code.emit8(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4C); code.emit8(0x24); code.emit8(8);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x4D); code.emit8(8);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24);
    code.emit8(0xF3); code.emit8(0xA4);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0xE9); size_t jBtDone = code.offset(); code.emit32(0);
    code.patchRel32(btB1, code.offset()); code.patchRel32(btB2, code.offset());
    emitHeapConstStr("", 0);
    code.patchRel32(jBtDone, code.offset());
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    stubs.bufActiveCount = code.offset();
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2A08ULL);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x03);
    code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // stdlib regex (literal + '.' wildcard substring match / find)
    // -------------------------------------------------------------------------
    stubs.regexIsMatch = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x07);                 // r8 = pat->ptr
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x4F); code.emit8(8);  // r9 = pat->len
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x16);                 // r10 = text->ptr
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x5E); code.emit8(8);  // r11 = text->len
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xC9);
    code.emit8(0x0F); code.emit8(0x84); size_t jRmHit0 = code.offset(); code.emit32(0);
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xE4);                 // r12 = i = 0
    size_t jRmOuter = code.offset();
    code.emit8(0x4F); code.emit8(0x8D); code.emit8(0x2C); code.emit8(0x0C); // r13 = i + patLen
    code.emit8(0x4D); code.emit8(0x39); code.emit8(0xDD);
    code.emit8(0x0F); code.emit8(0x87); size_t jRmMiss = code.offset(); code.emit32(0);
    code.emit8(0x31); code.emit8(0xC9);                                   // rcx = k = 0
    size_t jRmInner = code.offset();
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xC9);
    code.emit8(0x0F); code.emit8(0x83); size_t jRmHit = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x08); // al = pat[k]
    code.emit8(0x3C); code.emit8('.');
    code.emit8(0x0F); code.emit8(0x84); size_t jRmWild = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8D); code.emit8(0x14); code.emit8(0x0C);
    code.emit8(0x41); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x14); code.emit8(0x12); // dl = text[i+k]
    code.emit8(0x38); code.emit8(0xD0);
    code.emit8(0x0F); code.emit8(0x85); size_t jRmNext = code.offset(); code.emit32(0);
    code.patchRel32(jRmWild, code.offset());
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); size_t jRmInB = code.offset(); code.emit32(0);
    code.patchRel32(jRmInB, jRmInner);
    code.patchRel32(jRmNext, code.offset());
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC4);
    code.emit8(0xE9); size_t jRmOutB = code.offset(); code.emit32(0);
    code.patchRel32(jRmOutB, jRmOuter);
    code.patchRel32(jRmHit0, code.offset());
    code.patchRel32(jRmHit, code.offset());
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xE9); size_t jRxDone = code.offset(); code.emit32(0);
    code.patchRel32(jRmMiss, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jRxDone, code.offset());
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // regexFullMatch(rdi=pat, rsi=text) -> rax=1/0
    stubs.regexFullMatch = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x47); code.emit8(8);
    code.emit8(0x48); code.emit8(0x3B); code.emit8(0x46); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x85); size_t jRfNo = code.offset(); code.emit32(0);
    code.emitRel32Call(stubs.regexIsMatch);
    code.emit8(0xC3);
    code.patchRel32(jRfNo, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    // regexFind(rdi=pat, rsi=text) -> rax=StrObj*
    stubs.regexFind = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC);                 // r12 = pat
    code.emitRel32Call(stubs.regexIsMatch);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x84); size_t jRfiMiss = code.offset(); code.emit32(0);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0);
    code.emit8(0xE9); size_t jRfiDone = code.offset(); code.emit32(0);
    code.patchRel32(jRfiMiss, code.offset());
    emitHeapConstStr("", 0);
    code.patchRel32(jRfiDone, code.offset());
    code.emit8(0x41); code.emit8(0x5C); code.emit8(0x5D); code.emit8(0xC3);

    // syncMutexIsLocked(rdi=handle) -> rax=1/0
    stubs.syncMutexIsLocked = code.offset();
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x8E); size_t jMilB1 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xFF); code.emit8(64);
    code.emit8(0x0F); code.emit8(0x87); size_t jMilB2 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2408ULL);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0xFB); code.emit8(static_cast<uint8_t>(-8));
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x95); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
    code.emit8(0xC3);
    code.patchRel32(jMilB1, code.offset()); code.patchRel32(jMilB2, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    // sysChdir(rdi=path) -> rax=1/0 (SYS_chdir=80)
    stubs.sysChdir = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emitRel32Call(stubs.toCStr);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0xB8); code.emit32(80); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x94); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
    code.emit8(0x5D); code.emit8(0xC3);

    // sysRename(rdi=oldPath, rsi=newPath) -> rax=1/0 (SYS_rename=82)
    stubs.sysRename = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF4);                 // r12 = newPath
    code.emitRel32Call(stubs.toCStr);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);                 // r13 = oldCStr
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emitRel32Call(stubs.toCStr);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);                 // rsi = newCStr
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);                 // rdi = oldCStr
    code.emit8(0xB8); code.emit32(82); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x94); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);
