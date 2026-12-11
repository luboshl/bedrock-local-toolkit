; Execute the actual emitted bridges with the game's observed stack alignment.
; Capture volatile integer/SIMD registers and flags after the bridge returns.
.const
testVector DWORD 11223344h, 55667788h, 12345678h, 76543210h
.code
public InvokeOwnBridge, InvokeDepthBridge, OwnContinueTest, OwnSkipTest, DepthContinueTest
public ClobberTrue, ClobberFalse
public InvokeHudBridge, InvokeLoopExitBridge, HudContinueTest
public LoopContinueTest, OtherLabelsTest, HudCleanupTest
public InvokeNamesMaskBridge, NamesMaskContinueTest
public InvokeNameRefreshBridge, CompareFilteredTest, KeepNameCacheTest, RefreshNameCacheTest

prepare MACRO
    push rbx
    push rdi
    push r12
    push rbp
    sub rsp,88h
    mov qword ptr [rsp+78h],r14
    mov qword ptr [rsp+70h],r8
    lea rbp,[rsp-48h]
    mov rbx,rdx
    mov r12,r8
    lea rdi,[rdx+8]
    mov rax,1122334455667788h
    mov r10,2233445566778899h
    mov r11,33445566778899AAh
    movdqu xmm0,xmmword ptr [testVector]
    movdqa xmm1,xmm0
    movdqa xmm2,xmm0
    movdqa xmm3,xmm0
    movdqa xmm4,xmm0
    movdqa xmm5,xmm0
ENDM

InvokeOwnBridge PROC
    prepare
    jmp rcx
InvokeOwnBridge ENDP

InvokeDepthBridge PROC
    prepare
    mov r14,rdi
    mov byte ptr [rsp+50h],7Ch
    cmp rax,rax
    jmp rcx
InvokeDepthBridge ENDP

InvokeHudBridge PROC
    prepare
    test r8,r8
    setne r14b
    mov al,dl
    jmp rcx
InvokeHudBridge ENDP

InvokeLoopExitBridge PROC
    prepare
    cmp rdx,0
    jmp rcx
InvokeLoopExitBridge ENDP

InvokeNamesMaskBridge PROC
    prepare
    lea rbp,[r9+160]
    sub rbp,2DE1h
    mov al,dl
    jmp rcx
InvokeNamesMaskBridge ENDP

InvokeNameRefreshBridge PROC
    prepare
    mov qword ptr [rsp+68h],r13
    mov r13,r8
    lea rbp,[r9-180h+161]
    jmp rcx
InvokeNameRefreshBridge ENDP

CompareFilteredTest PROC
    mov byte ptr [r9+160],1
    jmp restoreNameRegisters
CompareFilteredTest ENDP
KeepNameCacheTest PROC
    mov byte ptr [r9+160],0
    jmp restoreNameRegisters
KeepNameCacheTest ENDP
RefreshNameCacheTest PROC
    mov byte ptr [r9+160],2
    jmp restoreNameRegisters
RefreshNameCacheTest ENDP

restoreNameRegisters:
    mov r13,qword ptr [rsp+68h]
    jmp capture

NamesMaskContinueTest PROC
    jmp capture
NamesMaskContinueTest ENDP

HudContinueTest PROC
    mov byte ptr [r9+160],r14b
    jmp capture
HudContinueTest ENDP
LoopContinueTest PROC
    mov byte ptr [r9+160],0
    jmp capture
LoopContinueTest ENDP
OtherLabelsTest PROC
    mov byte ptr [r9+160],1
    jmp capture
OtherLabelsTest ENDP
HudCleanupTest PROC
    mov byte ptr [r9+160],2
    jmp capture
HudCleanupTest ENDP

OwnContinueTest PROC
    mov rax,qword ptr [rbx]
    mov byte ptr [r9+160],1
    jmp capture
OwnContinueTest ENDP
OwnSkipTest PROC
    mov byte ptr [r9+160],0
    jmp capture
OwnSkipTest ENDP
DepthContinueTest PROC
    mov qword ptr [r9],rax
    mov al,byte ptr [rsp+50h]
    mov byte ptr [r9+160],al
    mov rax,qword ptr [r9]
    jmp capture
DepthContinueTest ENDP

capture:
    mov qword ptr [r9],rax
    mov qword ptr [r9+8],rcx
    mov qword ptr [r9+16],rdx
    mov qword ptr [r9+24],r8
    mov qword ptr [r9+32],r9
    mov qword ptr [r9+40],r10
    mov qword ptr [r9+48],r11
    pushfq
    pop rax
    mov qword ptr [r9+56],rax
    movdqu xmmword ptr [r9+64],xmm0
    movdqu xmmword ptr [r9+80],xmm1
    movdqu xmmword ptr [r9+96],xmm2
    movdqu xmmword ptr [r9+112],xmm3
    movdqu xmmword ptr [r9+128],xmm4
    movdqu xmmword ptr [r9+144],xmm5
    mov r14,qword ptr [rsp+78h]
    add rsp,88h
    pop rbp
    pop r12
    pop rdi
    pop rbx
    ret

ClobberTrue PROC
    mov rax,rsp
    and eax,0Fh
    cmp eax,8
    jne badAlignment
    mov rcx,-1
    mov rdx,-1
    mov r8,-1
    mov r9,-1
    mov r10,-1
    mov r11,-1
    pxor xmm0,xmm0
    pxor xmm1,xmm1
    pxor xmm2,xmm2
    pxor xmm3,xmm3
    pxor xmm4,xmm4
    pxor xmm5,xmm5
    mov eax,1
    ret
badAlignment:
    mov eax,2
    ret
ClobberTrue ENDP
ClobberFalse PROC
    xor eax,eax
    ret
ClobberFalse ENDP
END
