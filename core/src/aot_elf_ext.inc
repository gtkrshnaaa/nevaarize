    // -------------------------------------------------------------------------
    // Phase 1 Extensions: base64Encode, hexDecode, sha1 (RFC 3174)
    // -------------------------------------------------------------------------

    // cryptoBase64Encode(rdi=StrObj*) -> rax=StrObj*
    stubs.cryptoBase64Encode = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(8);
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x27);                 // r12 = in->ptr
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x6F); code.emit8(8);  // r13 = in->len
    // outLen = ((inLen + 2) / 3) * 4
    code.emit8(0x49); code.emit8(0x8D); code.emit8(0x45); code.emit8(2);
    code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0xB9); code.emit32(3);
    code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF1);
    code.emit8(0x48); code.emit8(0xC1); code.emit8(0xE0); code.emit8(2);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6);                 // r14 = outLen
    // Allocate out StrObj*(outLen + 16)
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x78); code.emit8(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7);                 // r15 = out StrObj*
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x48); code.emit8(16);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x0F);                 // out->ptr = buf
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0x77); code.emit8(8);  // out->len = outLen
    // Allocate 64-byte alphabet into rbx
    emitHeapConstStr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", 64);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x18);                 // rbx = alpha->ptr
    // rcx = i = 0, r8 = out->ptr
    code.emit8(0x31); code.emit8(0xC9);
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x07);                 // r8 = out->ptr
    size_t jB64Loop = code.offset();
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xE9);                 // cmp i, inLen
    code.emit8(0x0F); code.emit8(0x83); size_t jB64Done = code.offset(); code.emit32(0);
    // b0 = in[i] << 16
    code.emit8(0x41); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x0C);
    code.emit8(0xC1); code.emit8(0xE0); code.emit8(16);
    // if i+1 < inLen: eax |= in[i+1] << 8
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x49); code.emit8(1);  // r9 = i+1
    code.emit8(0x4D); code.emit8(0x39); code.emit8(0xE9);
    code.emit8(0x0F); code.emit8(0x83); size_t jB64No1 = code.offset(); code.emit32(0);
    code.emit8(0x43); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x14); code.emit8(0x0C);
    code.emit8(0xC1); code.emit8(0xE2); code.emit8(8);
    code.emit8(0x09); code.emit8(0xD0);
    code.patchRel32(jB64No1, code.offset());
    // if i+2 < inLen: eax |= in[i+2]
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x51); code.emit8(2);  // r10 = i+2
    code.emit8(0x4D); code.emit8(0x39); code.emit8(0xEA);
    code.emit8(0x0F); code.emit8(0x83); size_t jB64No2 = code.offset(); code.emit32(0);
    code.emit8(0x43); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x14); code.emit8(0x14);
    code.emit8(0x09); code.emit8(0xD0);
    code.patchRel32(jB64No2, code.offset());
    // out[0] = alpha[(eax>>18)&63]
    code.emit8(0x89); code.emit8(0xC2); code.emit8(0xC1); code.emit8(0xEA); code.emit8(18);
    code.emit8(0x83); code.emit8(0xE2); code.emit8(63);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x14); code.emit8(0x13);
    code.emit8(0x41); code.emit8(0x88); code.emit8(0x10);
    // out[1] = alpha[(eax>>12)&63]
    code.emit8(0x89); code.emit8(0xC2); code.emit8(0xC1); code.emit8(0xEA); code.emit8(12);
    code.emit8(0x83); code.emit8(0xE2); code.emit8(63);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x14); code.emit8(0x13);
    code.emit8(0x41); code.emit8(0x88); code.emit8(0x50); code.emit8(1);
    // out[2] = (i+1 < inLen) ? alpha[(eax>>6)&63] : '='
    code.emit8(0x4D); code.emit8(0x39); code.emit8(0xE9);
    code.emit8(0x0F); code.emit8(0x83); size_t jB64Pad2 = code.offset(); code.emit32(0);
    code.emit8(0x89); code.emit8(0xC2); code.emit8(0xC1); code.emit8(0xEA); code.emit8(6);
    code.emit8(0x83); code.emit8(0xE2); code.emit8(63);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x14); code.emit8(0x13);
    code.emit8(0x41); code.emit8(0x88); code.emit8(0x50); code.emit8(2);
    code.emit8(0xE9); size_t jB64Ok2 = code.offset(); code.emit32(0);
    code.patchRel32(jB64Pad2, code.offset());
    code.emit8(0x41); code.emit8(0xC6); code.emit8(0x40); code.emit8(2); code.emit8('=');
    code.patchRel32(jB64Ok2, code.offset());
    // out[3] = (i+2 < inLen) ? alpha[eax&63] : '='
    code.emit8(0x4D); code.emit8(0x39); code.emit8(0xEA);
    code.emit8(0x0F); code.emit8(0x83); size_t jB64Pad3 = code.offset(); code.emit32(0);
    code.emit8(0x89); code.emit8(0xC2);
    code.emit8(0x83); code.emit8(0xE2); code.emit8(63);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x14); code.emit8(0x13);
    code.emit8(0x41); code.emit8(0x88); code.emit8(0x50); code.emit8(3);
    code.emit8(0xE9); size_t jB64Ok3 = code.offset(); code.emit32(0);
    code.patchRel32(jB64Pad3, code.offset());
    code.emit8(0x41); code.emit8(0xC6); code.emit8(0x40); code.emit8(3); code.emit8('=');
    code.patchRel32(jB64Ok3, code.offset());
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC1); code.emit8(3);  // i += 3
    code.emit8(0x49); code.emit8(0x83); code.emit8(0xC0); code.emit8(4);  // out += 4
    code.emit8(0xE9); size_t jB64Back = code.offset(); code.emit32(0);
    code.patchRel32(jB64Back, jB64Loop);
    code.patchRel32(jB64Done, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF8);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(8);
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // cryptoHexDecode(rdi=StrObj*) -> rax=StrObj*
    stubs.cryptoHexDecode = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x27);                 // r12 = in->ptr
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x6F); code.emit8(8);  // r13 = in->len
    code.emit8(0x49); code.emit8(0xD1); code.emit8(0xED);                 // r13 = inLen / 2
    code.emit8(0x49); code.emit8(0x8D); code.emit8(0x7D); code.emit8(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6);                 // r14 = out StrObj*
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x48); code.emit8(16);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x0E);                 // out->ptr = buf
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0x6E); code.emit8(8);  // out->len = outLen
    code.emit8(0x31); code.emit8(0xD2);                                   // rdx = i = 0
    auto emitNibble = [&](bool isHigh) {
        if (isHigh) {
            code.emit8(0x41); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x54); // in[2*i]
        } else {
            code.emit8(0x41); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x44); code.emit8(0x54); code.emit8(1); // in[2*i+1]
        }
        code.emit8(0x83); code.emit8(0xF8); code.emit8('9');
        code.emit8(0x0F); code.emit8(0x87); size_t jNotDig = code.offset(); code.emit32(0);
        code.emit8(0x83); code.emit8(0xE8); code.emit8('0');
        code.emit8(0xE9); size_t jDone = code.offset(); code.emit32(0);
        code.patchRel32(jNotDig, code.offset());
        code.emit8(0x83); code.emit8(0xF8); code.emit8('F');
        code.emit8(0x0F); code.emit8(0x87); size_t jLow = code.offset(); code.emit32(0);
        code.emit8(0x83); code.emit8(0xE8); code.emit8('A' - 10);
        code.emit8(0xE9); size_t jDone2 = code.offset(); code.emit32(0);
        code.patchRel32(jLow, code.offset());
        code.emit8(0x83); code.emit8(0xE8); code.emit8('a' - 10);
        code.patchRel32(jDone, code.offset());
        code.patchRel32(jDone2, code.offset());
        code.emit8(0x83); code.emit8(0xE0); code.emit8(0x0F);
    };
    size_t jHdLoop = code.offset();
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xEA);
    code.emit8(0x0F); code.emit8(0x83); size_t jHdDone = code.offset(); code.emit32(0);
    emitNibble(true);
    code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0xC1); code.emit8(0xE6); code.emit8(4);
    emitNibble(false);
    code.emit8(0x09); code.emit8(0xF0);
    code.emit8(0x88); code.emit8(0x04); code.emit8(0x11);                 // out[i] = al
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC2);
    code.emit8(0xE9); size_t jHdBack = code.offset(); code.emit32(0);
    code.patchRel32(jHdBack, jHdLoop);
    code.patchRel32(jHdDone, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF0);
    code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // cryptoSha1(rdi=StrObj*) -> rax=StrObj* (20 raw bytes, RFC 3174)
    // Stack layout [rsp + ...]:
    //   [0..319]   W[80] (uint32_t)
    //   [320..339] H[5]  (uint32_t)
    //   [344..351] padLen (uint64_t)
    //   [352..359] blockOff (uint64_t)
    //   [360..367] padBuf (uint8_t*)
    stubs.cryptoSha1 = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC); code.emit32(376); // 16-byte aligned
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x27);                 // r12 = in->ptr
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x6F); code.emit8(8);  // r13 = in->len
    // padLen = ((inLen + 9 + 63) / 64) * 64
    code.emit8(0x49); code.emit8(0x8D); code.emit8(0x45); code.emit8(72);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xE0); code.emit8(static_cast<uint8_t>(~63));
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x84); code.emit8(0x24); code.emit32(344);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x84); code.emit8(0x24); code.emit32(360); // padBuf
    // Zero padBuf
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x8C); code.emit8(0x24); code.emit32(344);
    code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0xF3); code.emit8(0xAA);                                   // rep stosb
    // Copy input bytes
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0xBC); code.emit8(0x24); code.emit32(360);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE9);
    code.emit8(0xF3); code.emit8(0xA4);                                   // rep movsb
    // Append 0x80
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x9C); code.emit8(0x24); code.emit32(360);
    code.emit8(0x42); code.emit8(0xC6); code.emit8(0x04); code.emit8(0x2B); code.emit8(0x80);
    // Append 64-bit big-endian bit length (inLen * 8) at padBuf[padLen - 8]
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0x48); code.emit8(0xC1); code.emit8(0xE0); code.emit8(3);
    code.emit8(0x48); code.emit8(0x0F); code.emit8(0xC8);                 // bswap rax (64-bit!)
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x94); code.emit8(0x24); code.emit32(344);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x44); code.emit8(0x13); code.emit8(static_cast<uint8_t>(-8));
    // Init H[0..4]
    code.emit8(0xC7); code.emit8(0x84); code.emit8(0x24); code.emit32(320); code.emit32(0x67452301u);
    code.emit8(0xC7); code.emit8(0x84); code.emit8(0x24); code.emit32(324); code.emit32(0xEFCDAB89u);
    code.emit8(0xC7); code.emit8(0x84); code.emit8(0x24); code.emit32(328); code.emit32(0x98BADCFEu);
    code.emit8(0xC7); code.emit8(0x84); code.emit8(0x24); code.emit32(332); code.emit32(0x10325476u);
    code.emit8(0xC7); code.emit8(0x84); code.emit8(0x24); code.emit32(336); code.emit32(0xC3D2E1F0u);
    // blockOff = 0
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x84); code.emit8(0x24); code.emit32(352); code.emit32(0);

    size_t jS1Blk = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x84); code.emit8(0x24); code.emit32(352);
    code.emit8(0x48); code.emit8(0x3B); code.emit8(0x84); code.emit8(0x24); code.emit32(344);
    code.emit8(0x0F); code.emit8(0x83); size_t jS1Done = code.offset(); code.emit32(0);
    // Load 16 big-endian words into W[0..15]
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x9C); code.emit8(0x24); code.emit32(360);
    code.emit8(0x48); code.emit8(0x01); code.emit8(0xC3);                 // rbx = padBuf + blockOff
    code.emit8(0x31); code.emit8(0xC9);                                   // t = 0
    size_t jS1Load = code.offset();
    code.emit8(0x83); code.emit8(0xF9); code.emit8(16);
    code.emit8(0x0F); code.emit8(0x83); size_t jS1Exp = code.offset(); code.emit32(0);
    code.emit8(0x8B); code.emit8(0x04); code.emit8(0x8B);                 // eax = [rbx + t*4]
    code.emit8(0x0F); code.emit8(0xC8);                                   // bswap eax
    code.emit8(0x89); code.emit8(0x04); code.emit8(0x8C);                 // W[t] = eax
    code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); size_t jS1LoadB = code.offset(); code.emit32(0);
    code.patchRel32(jS1LoadB, jS1Load);
    // Expand W[16..79]
    code.patchRel32(jS1Exp, code.offset());
    size_t jS1ExpL = code.offset();
    code.emit8(0x83); code.emit8(0xF9); code.emit8(80);
    code.emit8(0x0F); code.emit8(0x83); size_t jS1RndInit = code.offset(); code.emit32(0);
    code.emit8(0x8B); code.emit8(0x44); code.emit8(0x8C); code.emit8(static_cast<uint8_t>(-12)); // W[t-3]
    code.emit8(0x33); code.emit8(0x44); code.emit8(0x8C); code.emit8(static_cast<uint8_t>(-32)); // ^ W[t-8]
    code.emit8(0x33); code.emit8(0x44); code.emit8(0x8C); code.emit8(static_cast<uint8_t>(-56)); // ^ W[t-14]
    code.emit8(0x33); code.emit8(0x44); code.emit8(0x8C); code.emit8(static_cast<uint8_t>(-64)); // ^ W[t-16]
    code.emit8(0xD1); code.emit8(0xC0);                                   // rol eax, 1
    code.emit8(0x89); code.emit8(0x04); code.emit8(0x8C);
    code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); size_t jS1ExpB = code.offset(); code.emit32(0);
    code.patchRel32(jS1ExpB, jS1ExpL);
    // Init a=r8d, b=r9d, c=r10d, d=r11d, e=r14d
    code.patchRel32(jS1RndInit, code.offset());
    code.emit8(0x44); code.emit8(0x8B); code.emit8(0x84); code.emit8(0x24); code.emit32(320);
    code.emit8(0x44); code.emit8(0x8B); code.emit8(0x8C); code.emit8(0x24); code.emit32(324);
    code.emit8(0x44); code.emit8(0x8B); code.emit8(0x94); code.emit8(0x24); code.emit32(328);
    code.emit8(0x44); code.emit8(0x8B); code.emit8(0x9C); code.emit8(0x24); code.emit32(332);
    code.emit8(0x44); code.emit8(0x8B); code.emit8(0xB4); code.emit8(0x24); code.emit32(336);
    code.emit8(0x31); code.emit8(0xC9);                                   // t = 0
    size_t jS1Rnd = code.offset();
    code.emit8(0x83); code.emit8(0xF9); code.emit8(80);
    code.emit8(0x0F); code.emit8(0x83); size_t jS1Add = code.offset(); code.emit32(0);
    // Compute f in eax, k in edx
    code.emit8(0x83); code.emit8(0xF9); code.emit8(20);
    code.emit8(0x0F); code.emit8(0x83); size_t jS1G2 = code.offset(); code.emit32(0);
    // 0..19: f = (b & c) | (~b & d), k = 0x5A827999
    code.emit8(0x44); code.emit8(0x89); code.emit8(0xC8); code.emit8(0x44); code.emit8(0x21); code.emit8(0xD0); // eax = b&c
    code.emit8(0x44); code.emit8(0x89); code.emit8(0xCE); code.emit8(0xF7); code.emit8(0xD6); // esi = ~b
    code.emit8(0x44); code.emit8(0x21); code.emit8(0xDE); code.emit8(0x09); code.emit8(0xF0); // eax |= (~b&d)
    code.emit8(0xBA); code.emit32(0x5A827999u);
    code.emit8(0xE9); size_t jS1Mix1 = code.offset(); code.emit32(0);
    code.patchRel32(jS1G2, code.offset());
    code.emit8(0x83); code.emit8(0xF9); code.emit8(40);
    code.emit8(0x0F); code.emit8(0x83); size_t jS1G3 = code.offset(); code.emit32(0);
    // 20..39: f = b ^ c ^ d, k = 0x6ED9EBA1
    code.emit8(0x44); code.emit8(0x89); code.emit8(0xC8);
    code.emit8(0x44); code.emit8(0x31); code.emit8(0xD0);
    code.emit8(0x44); code.emit8(0x31); code.emit8(0xD8);
    code.emit8(0xBA); code.emit32(0x6ED9EBA1u);
    code.emit8(0xE9); size_t jS1Mix2 = code.offset(); code.emit32(0);
    code.patchRel32(jS1G3, code.offset());
    code.emit8(0x83); code.emit8(0xF9); code.emit8(60);
    code.emit8(0x0F); code.emit8(0x83); size_t jS1G4 = code.offset(); code.emit32(0);
    // 40..59: f = (b&c) | (b&d) | (c&d), k = 0x8F1BBCDC
    code.emit8(0x44); code.emit8(0x89); code.emit8(0xC8); code.emit8(0x44); code.emit8(0x21); code.emit8(0xD0); // b&c
    code.emit8(0x44); code.emit8(0x89); code.emit8(0xCE); code.emit8(0x44); code.emit8(0x21); code.emit8(0xDE); // b&d
    code.emit8(0x09); code.emit8(0xF0);
    code.emit8(0x44); code.emit8(0x89); code.emit8(0xD6); code.emit8(0x44); code.emit8(0x21); code.emit8(0xDE); // c&d
    code.emit8(0x09); code.emit8(0xF0);
    code.emit8(0xBA); code.emit32(0x8F1BBCDCu);
    code.emit8(0xE9); size_t jS1Mix3 = code.offset(); code.emit32(0);
    code.patchRel32(jS1G4, code.offset());
    // 60..79: f = b ^ c ^ d, k = 0xCA62C1D6
    code.emit8(0x44); code.emit8(0x89); code.emit8(0xC8);
    code.emit8(0x44); code.emit8(0x31); code.emit8(0xD0);
    code.emit8(0x44); code.emit8(0x31); code.emit8(0xD8);
    code.emit8(0xBA); code.emit32(0xCA62C1D6u);
    code.patchRel32(jS1Mix1, code.offset());
    code.patchRel32(jS1Mix2, code.offset());
    code.patchRel32(jS1Mix3, code.offset());
    // temp(esi) = rol32(a, 5) + f + e + k + W[t]
    code.emit8(0x44); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0xC1); code.emit8(0xC6); code.emit8(5);
    code.emit8(0x01); code.emit8(0xC6);                                   // + f
    code.emit8(0x44); code.emit8(0x01); code.emit8(0xF6);                 // + e
    code.emit8(0x01); code.emit8(0xD6);                                   // + k
    code.emit8(0x03); code.emit8(0x34); code.emit8(0x8C);                 // + W[t]
    // e=d; d=c; c=rol32(b,30); b=a; a=temp
    code.emit8(0x45); code.emit8(0x89); code.emit8(0xDE);
    code.emit8(0x45); code.emit8(0x89); code.emit8(0xD3);
    code.emit8(0x45); code.emit8(0x89); code.emit8(0xCA);
    code.emit8(0x41); code.emit8(0xC1); code.emit8(0xC2); code.emit8(30);
    code.emit8(0x45); code.emit8(0x89); code.emit8(0xC1);
    code.emit8(0x41); code.emit8(0x89); code.emit8(0xF0);
    code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); size_t jS1RndB = code.offset(); code.emit32(0);
    code.patchRel32(jS1RndB, jS1Rnd);
    // Add a..e to H[0..4]
    code.patchRel32(jS1Add, code.offset());
    code.emit8(0x44); code.emit8(0x01); code.emit8(0x84); code.emit8(0x24); code.emit32(320);
    code.emit8(0x44); code.emit8(0x01); code.emit8(0x8C); code.emit8(0x24); code.emit32(324);
    code.emit8(0x44); code.emit8(0x01); code.emit8(0x94); code.emit8(0x24); code.emit32(328);
    code.emit8(0x44); code.emit8(0x01); code.emit8(0x9C); code.emit8(0x24); code.emit32(332);
    code.emit8(0x44); code.emit8(0x01); code.emit8(0xB4); code.emit8(0x24); code.emit32(336);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0x84); code.emit8(0x24); code.emit32(352); code.emit8(64);
    code.emit8(0xE9); size_t jS1BlkB = code.offset(); code.emit32(0);
    code.patchRel32(jS1BlkB, jS1Blk);
    // Emit 20-byte big-endian StrObj*
    code.patchRel32(jS1Done, code.offset());
    code.emit8(0xBF); code.emit32(36);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x50); code.emit8(16);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x10);
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x40); code.emit8(8); code.emit32(20);
    for (int w = 0; w < 5; ++w) {
        code.emit8(0x8B); code.emit8(0x8C); code.emit8(0x24); code.emit32(320 + w * 4);
        code.emit8(0x0F); code.emit8(0xC9);                               // bswap ecx
        code.emit8(0x89); code.emit8(0x48); code.emit8(static_cast<uint8_t>(16 + w * 4));
    }
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xC4); code.emit32(376);
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // Dynamic RFC 6455 wsAccept(rdi=listenFd) -> rax=clientFd
    // Parses Sec-WebSocket-Key, appends magic GUID, computes SHA-1 -> Base64.
    // -------------------------------------------------------------------------
    stubs.wsAccept = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC); code.emit32(2056); // 16-byte aligned
    code.emitRel32Call(stubs.netTcpAccept);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jWa2Fail = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4);                 // r12 = clientFd
    // Read HTTP Upgrade request into [rsp..rsp+2048]
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0xBA); code.emit32(2047);
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x8E); size_t jWa2Close = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);                 // r13 = gotBytes
    code.emit8(0xC6); code.emit8(0x04); code.emit8(0x04); code.emit8(0);  // [rsp + rax] = 0

    // Search for "Sec-WebSocket-Key:" (18 bytes) case-insensitively on first char or exact
    emitHeapConstStr("Sec-WebSocket-Key:", 18);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x30);                 // rsi = [rax] (needle ptr)
    code.emit8(0x31); code.emit8(0xC9);                                   // rcx = i = 0
    size_t jSkLoop = code.offset();
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x41); code.emit8(18);
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xE8);                 // i + 18 > gotBytes?
    code.emit8(0x0F); code.emit8(0x87); size_t jWa2Close2 = code.offset(); code.emit32(0);
    // Compare 18 bytes at [rsp + rcx] vs [rsi] (case-insensitive ASCII OR 0x20)
    code.emit8(0x31); code.emit8(0xD2);                                   // rdx = k = 0
    size_t jSkCmp = code.offset();
    code.emit8(0x83); code.emit8(0xFA); code.emit8(18);
    code.emit8(0x0F); code.emit8(0x83); size_t jSkFound = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x04); code.emit8(0x11); // rax = i + k
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x04); // al = req[i+k]
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x3C); code.emit8(0x16); // dil = needle[k]
    code.emit8(0x0C); code.emit8(0x20);
    code.emit8(0x40); code.emit8(0x80); code.emit8(0xCF); code.emit8(0x20);
    code.emit8(0x40); code.emit8(0x38); code.emit8(0xF8);                 // cmp al, dil (REX!)
    code.emit8(0x0F); code.emit8(0x85); size_t jSkNext = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC2);
    code.emit8(0xE9); size_t jSkCmpB = code.offset(); code.emit32(0);
    code.patchRel32(jSkCmpB, jSkCmp);
    code.patchRel32(jSkNext, code.offset());
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); size_t jSkLoopB = code.offset(); code.emit32(0);
    code.patchRel32(jSkLoopB, jSkLoop);

    // Found header at i; skip leading spaces after ':'
    code.patchRel32(jSkFound, code.offset());
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC1); code.emit8(18);
    size_t jSkTrim = code.offset();
    code.emit8(0x80); code.emit8(0x3C); code.emit8(0x0C); code.emit8(' ');
    code.emit8(0x0F); code.emit8(0x85); size_t jSkStart = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); size_t jSkTrimB = code.offset(); code.emit32(0);
    code.patchRel32(jSkTrimB, jSkTrim);

    // Measure key length up to '\r', '\n', ' ', or '\0'
    code.patchRel32(jSkStart, code.offset());
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x34); code.emit8(0x0C); // r14 = keyStart
    code.emit8(0x31); code.emit8(0xDB);                                   // rbx = keyLen = 0
    size_t jSkLen = code.offset();
    code.emit8(0x41); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x1E);
    code.emit8(0x3C); code.emit8(0);
    code.emit8(0x0F); code.emit8(0x84); size_t jSkLenD1 = code.offset(); code.emit32(0);
    code.emit8(0x3C); code.emit8('\r');
    code.emit8(0x0F); code.emit8(0x84); size_t jSkLenD2 = code.offset(); code.emit32(0);
    code.emit8(0x3C); code.emit8('\n');
    code.emit8(0x0F); code.emit8(0x84); size_t jSkLenD3 = code.offset(); code.emit32(0);
    code.emit8(0x3C); code.emit8(' ');
    code.emit8(0x0F); code.emit8(0x84); size_t jSkLenD4 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0xE9); size_t jSkLenB = code.offset(); code.emit32(0);
    code.patchRel32(jSkLenB, jSkLen);
    code.patchRel32(jSkLenD1, code.offset());
    code.patchRel32(jSkLenD2, code.offset());
    code.patchRel32(jSkLenD3, code.offset());
    code.patchRel32(jSkLenD4, code.offset());

    // Build concat StrObj*(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x7B); code.emit8(36 + 16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7);                 // r15 = concat StrObj*
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x78); code.emit8(16); // rdi = concat->buf
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x3F);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x43); code.emit8(36);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x47); code.emit8(8);  // concat->len = keyLen + 36
    // Copy key bytes
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF6);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xD9);
    code.emit8(0xF3); code.emit8(0xA4);                                   // rep movsb (advances rdi!)
    // Copy 36-byte RFC 6455 magic GUID
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFE);                 // save concat buf cursor in r14
    emitHeapConstStr("258EAFA5-E914-47DA-95CA-C5AB0DC85B11", 36);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x30);                 // rsi = guid ptr
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7);                 // rdi = concat buf + keyLen
    code.emit8(0xB9); code.emit32(36);
    code.emit8(0xF3); code.emit8(0xA4);
    // accept = base64Encode(sha1(concat))
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emitRel32Call(stubs.cryptoSha1);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emitRel32Call(stubs.cryptoBase64Encode);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7);                 // r15 = accept StrObj*
    // Send 101 header prefix
    emitHeapConstStr("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ", 97);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x30);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(8);
    code.emit8(0xB8); code.emit32(1); code.emit8(0x0F); code.emit8(0x05);
    // Send dynamic Sec-WebSocket-Accept
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x37);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x57); code.emit8(8);
    code.emit8(0xB8); code.emit32(1); code.emit8(0x0F); code.emit8(0x05);
    // Send "\r\n\r\n"
    emitHeapConstStr("\r\n\r\n", 4);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x30);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(8);
    code.emit8(0xB8); code.emit32(1); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0);                 // return clientFd
    code.emit8(0xE9); size_t jWa2Done = code.offset(); code.emit32(0);
    code.patchRel32(jWa2Close, code.offset());
    code.patchRel32(jWa2Close2, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jWa2Fail, code.offset());
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0xC0); code.emit32(static_cast<uint32_t>(-1));
    code.patchRel32(jWa2Done, code.offset());
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xC4); code.emit32(2056);
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);
