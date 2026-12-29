    // G016: Freestanding async-signal-safe runtime fault handler for True AOT ELF64.
    // sigRestorer: SYS_rt_sigreturn (15)
    size_t sigRestorerOff = code.offset();
    code.emit8(0xB8); code.emit32(15);
    code.emit8(0x0F); code.emit8(0x05);

    // faultHandler(rdi=sig): writes {"level":"fatal","runtime":"aot","signal":<sig>,"exit":<128+sig>}\n
    // directly to stderr (fd=2) using stack buffer only, then SYS_exit_group(128 + sig).
    size_t faultHandlerOff = code.offset();
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // mov r12, rdi (sig)
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(0x80); // sub rsp, 128

    // Copy prefix literal (41 bytes) onto [rsp+0..40]
    static constexpr char kFaultPrefix[] = "{\"level\":\"fatal\",\"runtime\":\"aot\",\"signal\":";
    constexpr size_t kFaultPrefixLen = sizeof(kFaultPrefix) - 1; // 42
    for (size_t i = 0; i < kFaultPrefixLen; ++i) {
        code.emit8(0xC6); code.emit8(0x44); code.emit8(0x24);
        code.emit8(static_cast<uint8_t>(i));
        code.emit8(static_cast<uint8_t>(kFaultPrefix[i]));
    }
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x5C); code.emit8(0x24);
    code.emit8(static_cast<uint8_t>(kFaultPrefixLen)); // lea rbx, [rsp + 42]

    // Helper: write decimal uint64 in rax at [rbx], advance rbx (uses rcx, rdx, r8)
    auto emitAppendDec = [&]() {
        code.emit8(0x49); code.emit8(0x89); code.emit8(0xE0); // mov r8, rsp
        code.emit8(0x49); code.emit8(0x83); code.emit8(0xC0); code.emit8(0x60); // add r8, 96 (scratch)
        code.emit8(0x4D); code.emit8(0x89); code.emit8(0xC1); // mov r9, r8
        code.emit8(0xB9); code.emit32(10);                    // mov ecx, 10
        size_t divLoop = code.offset();
        code.emit8(0x31); code.emit8(0xD2);                   // xor edx, edx
        code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF1); // div rcx
        code.emit8(0x80); code.emit8(0xC2); code.emit8('0');  // add dl, '0'
        code.emit8(0x41); code.emit8(0x88); code.emit8(0x11); // mov [r9], dl
        code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC1); // inc r9
        code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // test rax, rax
        code.emit8(0x75);
        code.emit8(static_cast<uint8_t>(static_cast<int8_t>(static_cast<int64_t>(divLoop) - static_cast<int64_t>(code.offset() + 1))));
        size_t revLoop = code.offset();
        code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC9); // dec r9
        code.emit8(0x41); code.emit8(0x8A); code.emit8(0x01); // mov al, [r9]
        code.emit8(0x88); code.emit8(0x03);                   // mov [rbx], al
        code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3); // inc rbx
        code.emit8(0x4D); code.emit8(0x39); code.emit8(0xC1); // cmp r9, r8
        code.emit8(0x75);
        code.emit8(static_cast<uint8_t>(static_cast<int8_t>(static_cast<int64_t>(revLoop) - static_cast<int64_t>(code.offset() + 1))));
    };

    // Append signal number
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0); // mov rax, r12
    emitAppendDec();

    // Append ,"exit":
    static constexpr char kFaultMid[] = ",\"exit\":";
    constexpr size_t kFaultMidLen = sizeof(kFaultMid) - 1;
    for (size_t i = 0; i < kFaultMidLen; ++i) {
        code.emit8(0xC6); code.emit8(0x03); code.emit8(static_cast<uint8_t>(kFaultMid[i]));
        code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3); // inc rbx
    }

    // Append exit code (128 + sig)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0); // mov rax, r12
    code.emit8(0x48); code.emit8(0x05); code.emit32(128); // add rax, 128
    emitAppendDec();

    // Append }\n
    code.emit8(0xC6); code.emit8(0x03); code.emit8('}');
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0xC6); code.emit8(0x03); code.emit8('\n');
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);

    // SYS_write(2, rsp, rbx - rsp)
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xDA); // mov rdx, rbx
    code.emit8(0x48); code.emit8(0x29); code.emit8(0xE2); // sub rdx, rsp
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6); // mov rsi, rsp
    code.emit8(0xBF); code.emit32(2);                     // mov edi, 2 (stderr)
    code.emit8(0xB8); code.emit32(1);                     // mov eax, 1 (SYS_write)
    code.emit8(0x0F); code.emit8(0x05);                   // syscall

    // SYS_exit_group(128 + sig)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7); // mov rdi, r12
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xC7); code.emit32(128);
    code.emit8(0xB8); code.emit32(231);                   // SYS_exit_group
    code.emit8(0x0F); code.emit8(0x05);

    // installFaultHandlers(): installs faultHandler for SIGILL(4), SIGABRT(6), SIGFPE(8), SIGSEGV(11)
    stubs.installFaultHandlers = code.offset();
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(0x28); // sub rsp, 40
    code.emit8(0x48); code.emit8(0xB8); code.emit64(kElfBaseAddr + kElfCodeOffset + faultHandlerOff);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x04); code.emit8(0x24); // [rsp+0] = sa_handler
    code.emit8(0x48); code.emit8(0xB8); code.emit64(0x04000000ULL);         // SA_RESTORER
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x44); code.emit8(0x24); code.emit8(8); // [rsp+8] = sa_flags
    code.emit8(0x48); code.emit8(0xB8); code.emit64(kElfBaseAddr + kElfCodeOffset + sigRestorerOff);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // [rsp+16] = sa_restorer
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x44); code.emit8(0x24); code.emit8(24); code.emit32(0); // [rsp+24] = sa_mask

    static constexpr uint32_t kFaultSigs[] = {4, 6, 8, 11};
    for (uint32_t sig : kFaultSigs) {
        code.emit8(0xBF); code.emit32(sig);                   // mov edi, sig
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6); // mov rsi, rsp
        code.emit8(0x31); code.emit8(0xD2);                   // xor edx, edx (oact=NULL)
        code.emit8(0x41); code.emit8(0xBA); code.emit32(8);   // mov r10d, 8 (sigsetsize)
        code.emit8(0xB8); code.emit32(13);                    // mov eax, 13 (SYS_rt_sigaction)
        code.emit8(0x0F); code.emit8(0x05);                   // syscall
    }
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(0x28); // add rsp, 40
    code.emit8(0xC3);                                                       // ret
