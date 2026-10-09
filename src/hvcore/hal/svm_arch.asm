; ============================================================================
; svm_arch.asm — AMD-V launch, bounded VMEXIT profiling, and native ejection.
; Raw opcodes avoid assembler-version ambiguity for SVM instructions:
;   VMRUN  0F 01 D8   VMMCALL 0F 01 D9   VMLOAD 0F 01 DA
;   VMSAVE 0F 01 DB   STGI    0F 01 DC   CLGI    0F 01 DD
;
; Host descriptor at VMRUN (32 bytes, 16-byte aligned):
;   +00 VMCB PA, +08 PVCPU, +10 profile buffer, +18 reserved.
; VMEXIT frame (480 bytes): shadow(32), locals(32), GUEST_REGS(160),
; XMM0-XMM15(256).  C and MASM offsets are contract-tested.
; ============================================================================
EXTERN SvmPrepareLaunch          : PROC
EXTERN HvSvmDispatchExitFast     : PROC
EXTERN HvSvmDispatchExitFailure  : PROC
EXTERN SvmPrepareNativeReturn    : PROC
EXTERN SvmRestorePanic           : PROC

SVM_FAST_RESUME            EQU 1
SVM_FAST_SLOW              EQU 2
SVM_ACTION_LAUNCH_FAIL     EQU 3
SVM_ACTION_NATIVE_RETURN   EQU 4
SVM_ACTION_PROBE_RETURN    EQU 5

SVM_PROFILE_SAMPLE_LIMIT   EQU 256
SVM_PROFILE_SAMPLES_OFFSET EQU 40h
SVM_PROFILE_INVALID_INDEX  EQU 0FFFFFFFFh

SVM_EXIT_FRAME_SIZE        EQU 1E0h
SVM_LOCAL_PROFILE          EQU 020h
SVM_LOCAL_INDEX            EQU 028h
SVM_LOCAL_ACTION           EQU 02Ch
SVM_LOCAL_RFLAGS           EQU 030h
SVM_REGS                   EQU 040h
SVM_XMM                    EQU 0E0h
SVM_HOST_VMCB              EQU 1E0h
SVM_HOST_VCPU              EQU 1E8h
SVM_HOST_PROFILE           EQU 1F0h

REG_R15                     EQU 000h
REG_R14                     EQU 008h
REG_R13                     EQU 010h
REG_R12                     EQU 018h
REG_R11                     EQU 020h
REG_R10                     EQU 028h
REG_R9                      EQU 030h
REG_R8                      EQU 038h
REG_RDI                     EQU 040h
REG_RSI                     EQU 048h
REG_RBP                     EQU 050h
REG_RBX                     EQU 058h
REG_RDX                     EQU 060h
REG_RCX                     EQU 068h
REG_RAX                     EQU 070h
REG_T0                      EQU 078h
REG_T1                      EQU 080h
REG_T2                      EQU 088h
REG_T3                      EQU 090h
REG_VMENTRY                 EQU 098h

PROFILE_TSC MACRO target
    lfence
    rdtsc
    shl rdx, 32
    or  rax, rdx
    lfence
    mov target, rax
ENDM

SAVE_XMM_STATE MACRO
    movdqu [rsp+SVM_XMM+000h], xmm0
    movdqu [rsp+SVM_XMM+010h], xmm1
    movdqu [rsp+SVM_XMM+020h], xmm2
    movdqu [rsp+SVM_XMM+030h], xmm3
    movdqu [rsp+SVM_XMM+040h], xmm4
    movdqu [rsp+SVM_XMM+050h], xmm5
    movdqu [rsp+SVM_XMM+060h], xmm6
    movdqu [rsp+SVM_XMM+070h], xmm7
    movdqu [rsp+SVM_XMM+080h], xmm8
    movdqu [rsp+SVM_XMM+090h], xmm9
    movdqu [rsp+SVM_XMM+0A0h], xmm10
    movdqu [rsp+SVM_XMM+0B0h], xmm11
    movdqu [rsp+SVM_XMM+0C0h], xmm12
    movdqu [rsp+SVM_XMM+0D0h], xmm13
    movdqu [rsp+SVM_XMM+0E0h], xmm14
    movdqu [rsp+SVM_XMM+0F0h], xmm15
ENDM

RESTORE_XMM_STATE MACRO
    movdqu xmm0,  [rsp+SVM_XMM+000h]
    movdqu xmm1,  [rsp+SVM_XMM+010h]
    movdqu xmm2,  [rsp+SVM_XMM+020h]
    movdqu xmm3,  [rsp+SVM_XMM+030h]
    movdqu xmm4,  [rsp+SVM_XMM+040h]
    movdqu xmm5,  [rsp+SVM_XMM+050h]
    movdqu xmm6,  [rsp+SVM_XMM+060h]
    movdqu xmm7,  [rsp+SVM_XMM+070h]
    movdqu xmm8,  [rsp+SVM_XMM+080h]
    movdqu xmm9,  [rsp+SVM_XMM+090h]
    movdqu xmm10, [rsp+SVM_XMM+0A0h]
    movdqu xmm11, [rsp+SVM_XMM+0B0h]
    movdqu xmm12, [rsp+SVM_XMM+0C0h]
    movdqu xmm13, [rsp+SVM_XMM+0D0h]
    movdqu xmm14, [rsp+SVM_XMM+0E0h]
    movdqu xmm15, [rsp+SVM_XMM+0F0h]
ENDM

.CODE

; BOOLEAN SvmAsmLaunchGuest(PVCPU vcpu)
SvmAsmLaunchGuest PROC
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    ; Entry rsp=8 mod16; 15 pushes => 0 mod16. Reserve ABI shadow.
    sub rsp, 20h
    mov rcx, [rsp+20h+68h]       ; original RCX = PVCPU
    lea rdx, [rsp+20h]           ; guest RSP = saved-register frame
    lea r8, SvmGuestEntry
    call SvmPrepareLaunch        ; RAX = dedicated host RSP, or zero
    add rsp, 20h
    test rax, rax
    jz SvmLaunchFailPops

    mov rsp, rax                 ; immutable SVM_HOST_DESCRIPTOR
    mov rax, [rsp]               ; VMCB PA
    DB 0Fh, 01h, 0DAh            ; VMLOAD RAX
    DB 0Fh, 01h, 0DDh            ; CLGI
SvmDoVmrun:
    mov rax, [rsp]               ; VMCB PA
    DB 0Fh, 01h, 0D8h            ; VMRUN

; Hardware resumes here after every #VMEXIT with host RSP restored.
SvmVmexit:
    mov rax, [rsp]
    DB 0Fh, 01h, 0DBh            ; VMSAVE guest hidden state
    sub rsp, SVM_EXIT_FRAME_SIZE

    ; Save all guest-visible GPRs before RDTSC uses RAX/RDX.
    pushfq
    pop rax
    mov [rsp+SVM_LOCAL_RFLAGS], rax
    mov [rsp+SVM_REGS+REG_R15], r15
    mov [rsp+SVM_REGS+REG_R14], r14
    mov [rsp+SVM_REGS+REG_R13], r13
    mov [rsp+SVM_REGS+REG_R12], r12
    mov [rsp+SVM_REGS+REG_R11], r11
    mov [rsp+SVM_REGS+REG_R10], r10
    mov [rsp+SVM_REGS+REG_R9],  r9
    mov [rsp+SVM_REGS+REG_R8],  r8
    mov [rsp+SVM_REGS+REG_RDI], rdi
    mov [rsp+SVM_REGS+REG_RSI], rsi
    mov [rsp+SVM_REGS+REG_RBP], rbp
    mov [rsp+SVM_REGS+REG_RBX], rbx
    mov [rsp+SVM_REGS+REG_RDX], rdx
    mov [rsp+SVM_REGS+REG_RCX], rcx
    mov qword ptr [rsp+SVM_REGS+REG_RAX], 0 ; guest RAX lives in VMCB

    SAVE_XMM_STATE

    xor eax, eax
    mov [rsp+SVM_REGS+REG_T0], rax
    mov [rsp+SVM_REGS+REG_T1], rax
    mov [rsp+SVM_REGS+REG_T2], rax
    mov [rsp+SVM_REGS+REG_T3], rax
    mov [rsp+SVM_REGS+REG_VMENTRY], rax
    mov [rsp+SVM_LOCAL_PROFILE], rax
    mov dword ptr [rsp+SVM_LOCAL_INDEX], SVM_PROFILE_INVALID_INDEX

    ; Single writer: reserve no slot.  The index is published only after T3.
    mov r10, [rsp+SVM_HOST_PROFILE]
    test r10, r10
    jz SvmProfileT0Done
    mov ecx, dword ptr [r10]
    cmp ecx, SVM_PROFILE_SAMPLE_LIMIT
    jae SvmProfileT0Done
    mov [rsp+SVM_LOCAL_PROFILE], r10
    mov [rsp+SVM_LOCAL_INDEX], ecx
    PROFILE_TSC [rsp+SVM_REGS+REG_T0]
SvmProfileT0Done:

    cmp dword ptr [rsp+SVM_LOCAL_INDEX], SVM_PROFILE_INVALID_INDEX
    je SvmProfileT1Done
    PROFILE_TSC [rsp+SVM_REGS+REG_T1]
SvmProfileT1Done:
    lea rcx, [rsp+SVM_REGS]
    mov rdx, [rsp+SVM_HOST_VCPU]
    call HvSvmDispatchExitFast
    cmp eax, SVM_FAST_RESUME
    je SvmDispatchComplete

    ; Any non-resume fast result is diagnostic/terminal.  The failure path can
    ; never authorize VMRUN and owns all logging and global telemetry.
    lea rcx, [rsp+SVM_REGS]
    mov rdx, [rsp+SVM_HOST_VCPU]
    call HvSvmDispatchExitFailure
SvmDispatchComplete:
    mov [rsp+SVM_LOCAL_ACTION], eax

    cmp dword ptr [rsp+SVM_LOCAL_INDEX], SVM_PROFILE_INVALID_INDEX
    je SvmProfileComplete
    PROFILE_TSC [rsp+SVM_REGS+REG_T2]

    ; Validate the terminal action before publishing.  Unknown values fail
    ; closed and can never reach VMRUN.
    mov eax, [rsp+SVM_LOCAL_ACTION]
    cmp eax, SVM_FAST_RESUME
    je SvmActionValidated
    cmp eax, SVM_ACTION_LAUNCH_FAIL
    je SvmActionValidated
    cmp eax, SVM_ACTION_NATIVE_RETURN
    je SvmActionValidated
    cmp eax, SVM_ACTION_PROBE_RETURN
    je SvmActionValidated
    mov dword ptr [rsp+SVM_LOCAL_ACTION], SVM_ACTION_LAUNCH_FAIL
SvmActionValidated:
    PROFILE_TSC [rsp+SVM_REGS+REG_T3]

    ; Publish one complete 32-byte sample.  The locked increment is the sole
    ; release point; after 256 samples this entire block and all RDTSCs vanish.
SvmProfilePublish:
    mov r10, [rsp+SVM_LOCAL_PROFILE]
    mov ecx, [rsp+SVM_LOCAL_INDEX]
    mov eax, ecx
    shl rax, 5
    lea r11, [r10+rax+SVM_PROFILE_SAMPLES_OFFSET]
    mov rax, [rsp+SVM_REGS+REG_T0]
    mov [r11+00h], rax
    mov rax, [rsp+SVM_REGS+REG_T1]
    mov [r11+08h], rax
    mov rax, [rsp+SVM_REGS+REG_T2]
    mov [r11+10h], rax
    mov rax, [rsp+SVM_REGS+REG_T3]
    mov [r11+18h], rax
    lock inc dword ptr [r10]
SvmProfileComplete:

    mov eax, [rsp+SVM_LOCAL_ACTION]
    cmp eax, SVM_FAST_RESUME
    je SvmResumeGuest
    cmp eax, SVM_ACTION_PROBE_RETURN
    je SvmProbeNativeReturn
    cmp eax, SVM_ACTION_NATIVE_RETURN
    je SvmEjectNativeReturn
    jmp SvmLaunchInvalid

SvmResumeGuest:
    RESTORE_XMM_STATE
    mov r15, [rsp+SVM_REGS+REG_R15]
    mov r14, [rsp+SVM_REGS+REG_R14]
    mov r13, [rsp+SVM_REGS+REG_R13]
    mov r12, [rsp+SVM_REGS+REG_R12]
    mov r11, [rsp+SVM_REGS+REG_R11]
    mov r10, [rsp+SVM_REGS+REG_R10]
    mov r9,  [rsp+SVM_REGS+REG_R9]
    mov r8,  [rsp+SVM_REGS+REG_R8]
    mov rdi, [rsp+SVM_REGS+REG_RDI]
    mov rsi, [rsp+SVM_REGS+REG_RSI]
    mov rbp, [rsp+SVM_REGS+REG_RBP]
    mov rbx, [rsp+SVM_REGS+REG_RBX]
    mov rdx, [rsp+SVM_REGS+REG_RDX]
    mov rcx, [rsp+SVM_REGS+REG_RCX]
    add rsp, SVM_EXIT_FRAME_SIZE
    mov rax, [rsp]
    DB 0Fh, 01h, 0DAh            ; VMLOAD RAX
    DB 0Fh, 01h, 0DDh            ; CLGI
    jmp SvmDoVmrun

; Invalid/denied exit: restore native CPU state and return FALSE to C.
SvmLaunchInvalid:
    mov rbx, [rsp+SVM_HOST_VCPU]
    mov rcx, rbx
    call SvmPrepareNativeReturn
    test al, al
    jz SvmRestoreFailure
    RESTORE_XMM_STATE
    mov r8, [rsp+SVM_LOCAL_RFLAGS]
    push r8
    popfq
    mov rsp, [rbx]
SvmLaunchFailPops:
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    xor eax, eax
    ret

; Initial probe return uses SvmAsmLaunchGuest's 15-GPR frame.
SvmProbeNativeReturn:
    mov rbx, [rsp+SVM_HOST_VCPU]
    mov rcx, rbx
    call SvmPrepareNativeReturn
    test al, al
    jz SvmRestoreFailure
    RESTORE_XMM_STATE
    mov r8, [rsp+SVM_LOCAL_RFLAGS]
    mov rsp, [rbx]
    push r8
    popfq
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    mov eax, 1
    ret

SvmRestoreFailure:
    mov rcx, rbx
    mov rdx, [rsp+SVM_LOCAL_RFLAGS]
    call SvmRestorePanic
    ud2

; Persistent eject uses SvmAsmEject's eight-GPR frame.
SvmEjectNativeReturn:
    mov rbx, [rsp+SVM_HOST_VCPU]
    mov rcx, rbx
    call SvmPrepareNativeReturn
    test al, al
    jz SvmRestoreFailure
    RESTORE_XMM_STATE
    mov r8, [rsp+SVM_LOCAL_RFLAGS]
    mov rsp, [rbx]
    push r8
    popfq
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    mov eax, 1
    ret
SvmAsmLaunchGuest ENDP

PUBLIC SvmGuestEntry
SvmGuestEntry:
    ; Nasceu como guest: desempilha os 15 GPRs e retorna TRUE ao worker.
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    mov eax, 1
    ret

; BOOLEAN SvmAsmEject(PVCPU vcpu) — Fase R1: VMMCALL com magic de eject.
; O dispatcher reconhece SVM_HV_HCALL_EJECT e devolve NATIVE_RETURN, que
; restaura este frame de 8 GPRs (ver SvmEjectNativeReturn).
SvmAsmEject PROC
    push rbx
    push rbp
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    mov [rcx], rsp
    lea rax, SvmEjectReturn
    mov [rcx+8], rax
    mov rax, 00314A454D4D5648h      ; 'HVMMEJ1' — SVM_HV_HCALL_EJECT
    DB 0Fh, 01h, 0D9h            ; VMMCALL
SvmEjectReturn:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    mov eax, 1
    ret
SvmAsmEject ENDP

; VOID SvmAsmHypercallFlush(VOID) — P3-T: VMMCALL com magic em RAX.
; O dispatch reconhece o magic: FLUSH_GUEST + RESUME (nao ejeta).
SvmAsmHypercallFlush PROC
    mov rax, 04846564D4D434C31h      ; 'HVMMCL1' — SVM_HV_HCALL_FLUSH
    DB 0Fh, 01h, 0D9h                ; VMMCALL
    ret
SvmAsmHypercallFlush ENDP

; Probe-only guest: exactly one expected VMEXIT, then native restoration.
SvmAsmProbeGuest PROC
    DB 0Fh, 01h, 0D9h             ; VMMCALL
    ud2                            ; must never fall through
SvmAsmProbeGuest ENDP

SvmAsmVmSave PROC
    mov rax, rcx
    DB 0Fh, 01h, 0DBh            ; VMSAVE RAX
    ret
SvmAsmVmSave ENDP

SvmAsmVmLoad PROC
    mov rax, rcx
    DB 0Fh, 01h, 0DAh            ; VMLOAD RAX
    ret
SvmAsmVmLoad ENDP

SvmAsmStgi PROC
    DB 0Fh, 01h, 0DCh            ; STGI
    ret
SvmAsmStgi ENDP

SvmAsmLar PROC
    lar rax, rcx
    jz SvmLarDone
    mov rax, -1
SvmLarDone:
    ret
SvmAsmLar ENDP

SvmAsmLsl PROC
    lsl rax, rcx
    jz SvmLslDone
    mov rax, -1
SvmLslDone:
    ret
SvmAsmLsl ENDP

SvmAsmReadCs PROC
    xor eax, eax
    mov ax, cs
    ret
SvmAsmReadCs ENDP
SvmAsmReadSs PROC
    xor eax, eax
    mov ax, ss
    ret
SvmAsmReadSs ENDP
SvmAsmReadDs PROC
    xor eax, eax
    mov ax, ds
    ret
SvmAsmReadDs ENDP
SvmAsmReadEs PROC
    xor eax, eax
    mov ax, es
    ret
SvmAsmReadEs ENDP

END