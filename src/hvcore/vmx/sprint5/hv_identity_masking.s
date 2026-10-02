	.file	"hv_identity_masking.c"
	.text
	.p2align 4
	.type	HvpPolicySameMask, @function
HvpPolicySameMask:
	movl	8(%rsi), %edx
	xorl	%eax, %eax
	cmpl	%edx, 8(%rdi)
	je	.L11
.L1:
	ret
	.p2align 4,,10
	.p2align 3
.L11:
	movl	12(%rsi), %ecx
	cmpl	%ecx, 12(%rdi)
	jne	.L1
	movl	16(%rsi), %ecx
	cmpl	%ecx, 16(%rdi)
	jne	.L1
	movl	20(%rsi), %ecx
	cmpl	%ecx, 20(%rdi)
	jne	.L1
	movl	24(%rsi), %ecx
	cmpl	%ecx, 24(%rdi)
	jne	.L1
	movl	28(%rsi), %ecx
	cmpl	%ecx, 28(%rdi)
	jne	.L1
	movl	32(%rsi), %ecx
	cmpl	%ecx, 32(%rdi)
	jne	.L1
	movl	36(%rsi), %eax
	cmpl	%eax, 36(%rdi)
	sete	%al
	ret
	.size	HvpPolicySameMask, .-HvpPolicySameMask
	.p2align 4
	.type	HvpTelemetry.part.0, @function
HvpTelemetry.part.0:
	movq	(%rdi), %r11
	movl	%edx, %r10d
	movq	168(%rdi), %rdx
	movl	%esi, %r9d
	movq	%rcx, %r8
	movq	(%rdx), %rcx
	movq	64(%rdx), %rsi
	movq	%rcx, %rdi
	movl	16(%rdx), %eax
	subq	%rsi, %rdi
	movl	%eax, %esi
	cmpq	%rsi, %rdi
	jnb	.L15
	subl	$1, %eax
	andq	%rcx, %rax
	addq	$1, %rcx
	salq	$5, %rax
	movq	%r11, 136(%rdx,%rax)
	movl	20(%rdx), %esi
	movw	%r9w, 144(%rdx,%rax)
	movw	%si, 146(%rdx,%rax)
	movl	%r10d, 148(%rdx,%rax)
	movq	%r8, 152(%rdx,%rax)
	movq	%rcx, 128(%rdx,%rax)
	movq	%rcx, (%rdx)
	ret
	.p2align 4,,10
	.p2align 3
.L15:
	movq	8(%rdx), %rax
	addq	$1, %rax
	movq	%rax, 8(%rdx)
	ret
	.size	HvpTelemetry.part.0, .-HvpTelemetry.part.0
	.p2align 4
	.type	HvpMakeTransparentPolicies, @function
HvpMakeTransparentPolicies:
	movq	.LC0(%rip), %rax
	pxor	%xmm0, %xmm0
	movq	$0, 72(%rdi)
	movups	%xmm0, 4(%rdi)
	movups	%xmm0, 20(%rdi)
	movups	%xmm0, 40(%rdi)
	movups	%xmm0, 56(%rdi)
	movups	%xmm0, 80(%rdi)
	movl	$0, 36(%rdi)
	movl	$1, (%rdi)
	movl	$-1, 8(%rdi)
	movl	$-1, 16(%rdi)
	movl	$-1, 32(%rdi)
	movq	%rax, 24(%rdi)
	movl	$1073741824, 40(%rdi)
	movl	$1073741825, 52(%rdi)
	movl	$1866683976, 60(%rdi)
	movl	$1447585138, 68(%rdi)
	movl	$1701998403, 76(%rdi)
	movq	$0, 112(%rdi)
	movl	$1073741825, 80(%rdi)
	movl	$327682, 92(%rdi)
	movups	%xmm0, 96(%rdi)
	ret
	.size	HvpMakeTransparentPolicies, .-HvpMakeTransparentPolicies
	.p2align 4
	.type	HvpStagePolicy, @function
HvpStagePolicy:
	subq	$56, %rsp
	movq	%rsi, %r9
	movq	%fs:40, %r8
	movq	%r8, 40(%rsp)
	movq	%rcx, %r8
	movl	(%r8), %ecx
	movl	4(%r8), %eax
	movl	%ecx, %esi
	movl	%eax, %r10d
	shrl	$24, %esi
	sall	$8, %r10d
	andl	$256, %r10d
	andl	$192, %esi
	orl	%r10d, %esi
	movl	%ecx, %r10d
	salq	$32, %rcx
	andl	$63, %r10d
	orq	%rax, %rcx
	xorl	%eax, %eax
	orl	%r10d, %esi
	jmp	.L20
	.p2align 5
	.p2align 4,,10
	.p2align 3
.L18:
	addq	$1, %rax
	cmpq	$512, %rax
	je	.L26
.L20:
	cmpb	$0, (%rdx,%rax)
	je	.L18
	cmpq	%rcx, (%r9,%rax,8)
	jne	.L18
	movl	%esi, %eax
	addq	$6, %rax
.L25:
	salq	$5, %rax
	movq	%rsp, %rsi
	addq	%rdi, %rax
	movq	%r8, %rdi
	movdqa	16(%rax), %xmm0
	movdqa	(%rax), %xmm1
	movups	%xmm0, 24(%rsp)
	movups	%xmm1, 8(%rsp)
	call	HvpPolicySameMask
	xorl	$1, %eax
	movzbl	%al, %eax
	sall	$2, %eax
.L17:
	movq	40(%rsp), %rdx
	subq	%fs:40, %rdx
	jne	.L27
	addq	$56, %rsp
	ret
.L26:
	cmpb	$0, (%rdx,%rsi)
	jne	.L28
	movdqu	8(%r8), %xmm1
	movdqu	24(%r8), %xmm0
	leaq	6(%rsi), %rax
	salq	$5, %rax
	movaps	%xmm1, (%rdi,%rax)
	movaps	%xmm0, 16(%rdi,%rax)
	xorl	%eax, %eax
	movq	%rcx, (%r9,%rsi,8)
	movb	$1, (%rdx,%rsi)
	jmp	.L17
.L28:
	leaq	6(%rsi), %rax
	jmp	.L25
.L27:
	call	__stack_chk_fail@PLT
	.size	HvpStagePolicy, .-HvpStagePolicy
	.p2align 4
	.globl	HvpCrc32
	.type	HvpCrc32, @function
HvpCrc32:
	endbr64
	testq	%rdi, %rdi
	jne	.L36
	xorl	%eax, %eax
	testl	%esi, %esi
	je	.L35
	ret
.L36:
	testl	%esi, %esi
	je	.L35
	movl	%esi, %esi
	movl	$-1, %eax
	addq	%rdi, %rsi
	.p2align 4
	.p2align 3
.L33:
	movzbl	(%rdi), %edx
	xorl	%edx, %eax
	movl	$8, %edx
	.p2align 5
	.p2align 4
	.p2align 3
.L32:
	movl	%eax, %ecx
	andl	$1, %eax
	negl	%eax
	shrl	%ecx
	andl	$-306674912, %eax
	xorl	%ecx, %eax
	subl	$1, %edx
	jne	.L32
	addq	$1, %rdi
	cmpq	%rsi, %rdi
	jne	.L33
	ret
.L35:
	movl	$-1, %eax
	ret
	.size	HvpCrc32, .-HvpCrc32
	.p2align 4
	.globl	HvpIdentityBuildTransparentPolicy
	.type	HvpIdentityBuildTransparentPolicy, @function
HvpIdentityBuildTransparentPolicy:
	endbr64
	subq	$136, %rsp
	movq	%fs:40, %rax
	movq	%rax, 120(%rsp)
	xorl	%eax, %eax
	testq	%rdi, %rdi
	je	.L45
	movl	%esi, %ecx
	testl	%esi, %esi
	je	.L45
	movq	%rdi, %rdx
	movq	%rsp, %rdi
	movq	%rsp, %rsi
	call	HvpMakeTransparentPolicies
	movl	$3, %eax
	movq	(%rsp), %rdi
	cmpl	%eax, %ecx
	cmovbe	%ecx, %eax
	movq	%rdi, (%rdx)
	leal	(%rax,%rax,4), %ecx
	sall	$3, %ecx
	movl	%ecx, %edi
	movq	-8(%rsp,%rdi), %r8
	movq	%r8, -8(%rdx,%rdi)
	leaq	8(%rdx), %rdi
	andq	$-8, %rdi
	subq	%rdi, %rdx
	addl	%edx, %ecx
	subq	%rdx, %rsi
	shrl	$3, %ecx
	rep movsq
	jmp	.L42
	.p2align 4,,10
	.p2align 3
.L45:
	xorl	%eax, %eax
.L42:
	movq	120(%rsp), %rdx
	subq	%fs:40, %rdx
	jne	.L47
	addq	$136, %rsp
	ret
.L47:
	call	__stack_chk_fail@PLT
	.size	HvpIdentityBuildTransparentPolicy, .-HvpIdentityBuildTransparentPolicy
	.p2align 4
	.globl	HvpIdentitySnapshotValid
	.type	HvpIdentitySnapshotValid, @function
HvpIdentitySnapshotValid:
	endbr64
	pushq	%rbp
	movq	%rsp, %rbp
	andq	$-64, %rsp
	addq	$-128, %rsp
	movq	%fs:40, %rax
	movq	%rax, 120(%rsp)
	xorl	%eax, %eax
	testq	%rdi, %rdi
	je	.L51
	movq	(%rdi), %r8
	testb	$1, %r8b
	jne	.L51
	cmpl	$894847304, 64(%rdi)
	jne	.L51
	cmpl	$327682, 68(%rdi)
	je	.L65
	.p2align 4
	.p2align 3
.L51:
	xorl	%eax, %eax
.L48:
	movq	120(%rsp), %rdx
	subq	%fs:40, %rdx
	jne	.L66
	leave
	ret
.L65:
	movl	72(%rdi), %eax
	testb	$1, %al
	je	.L51
	movq	96(%rdi), %rcx
	movq	104(%rdi), %rdx
	movl	$0, 12(%rsp)
	movq	80(%rdi), %rsi
	movq	.LC2(%rip), %r9
	movl	%eax, 8(%rsp)
	movl	$-1, %eax
	movq	88(%rdi), %xmm0
	movdqa	112(%rdi), %xmm1
	movq	%rcx, 32(%rsp)
	movq	%rdx, 40(%rsp)
	movl	76(%rdi), %r10d
	movq	%r9, (%rsp)
	leaq	60(%rsp), %r9
	movq	%rsi, 16(%rsp)
	movq	%rsp, %rsi
	movq	%xmm0, 24(%rsp)
	movaps	%xmm1, 48(%rsp)
	.p2align 4
	.p2align 3
.L53:
	movzbl	(%rsi), %edx
	xorl	%edx, %eax
	movl	$8, %edx
	.p2align 5
	.p2align 4
	.p2align 3
.L52:
	movl	%eax, %ecx
	andl	$1, %eax
	negl	%eax
	shrl	%ecx
	andl	$-306674912, %eax
	xorl	%ecx, %eax
	subl	$1, %edx
	jne	.L52
	addq	$1, %rsi
	cmpq	%rsi, %r9
	jne	.L53
	cmpl	%eax, %r10d
	jne	.L51
	movd	%xmm0, %r10d
	leaq	16576(%rdi), %rsi
	movl	$-1, %eax
	leaq	32960(%rdi), %r9
	.p2align 4
	.p2align 3
.L55:
	movzbl	(%rsi), %edx
	xorl	%edx, %eax
	movl	$8, %edx
	.p2align 5
	.p2align 4
	.p2align 3
.L54:
	movl	%eax, %ecx
	andl	$1, %eax
	negl	%eax
	shrl	%ecx
	andl	$-306674912, %eax
	xorl	%ecx, %eax
	subl	$1, %edx
	jne	.L54
	addq	$1, %rsi
	cmpq	%r9, %rsi
	jne	.L55
	cmpl	%eax, %r10d
	jne	.L51
	movq	(%rdi), %rax
	cmpq	%rax, %r8
	sete	%al
	jmp	.L48
.L66:
	call	__stack_chk_fail@PLT
	.size	HvpIdentitySnapshotValid, .-HvpIdentitySnapshotValid
	.p2align 4
	.globl	HvpIdentityPublishConfig
	.type	HvpIdentityPublishConfig, @function
HvpIdentityPublishConfig:
	endbr64
	pushq	%rbp
	movq	%rsp, %rbp
	pushq	%r15
	pushq	%r14
	pushq	%r13
	pushq	%r12
	pushq	%rbx
	andq	$-64, %rsp
	subq	$4096, %rsp
	orq	$0, (%rsp)
	subq	$896, %rsp
	movq	%rcx, 104(%rsp)
	movq	%r8, 96(%rsp)
	movq	%fs:40, %rax
	movq	%rax, 4984(%rsp)
	xorl	%eax, %eax
	testq	%rdi, %rdi
	je	.L102
	movq	%rdi, %r15
	movl	%edx, %r10d
	testq	%rsi, %rsi
	jne	.L103
	testl	%edx, %edx
	jne	.L102
.L103:
	movq	(%r15), %rax
	movq	%rax, %rbx
	andl	$1, %ebx
	jne	.L119
	leaq	1(%rax), %rdx
	lock cmpxchgq	%rdx, (%r15)
	movq	%rax, 112(%rsp)
	jne	.L119
	leaq	240(%rsp), %rdx
	leaq	4464(%rsp), %r12
	movl	$64, %ecx
	movq	%rdx, %rdi
	leaq	192(%r15), %r11
	call	HvpMakeTransparentPolicies
	movq	%rbx, %rax
	movq	%r12, %rdi
	movdqa	.LC3(%rip), %xmm0
	rep stosq
	movl	$512, %ecx
	leaq	368(%rsp), %rdi
	rep stosq
	movq	%r11, %rax
	leaq	16576(%r15), %rdi
	movq	%r11, %rcx
	.p2align 4
	.p2align 4
	.p2align 3
.L75:
	movaps	%xmm0, (%rcx)
	addq	$32, %rcx
	movaps	%xmm0, -16(%rcx)
	cmpq	%rcx, %rdi
	jne	.L75
	movq	%rax, 120(%rsp)
	movq	%rdx, %r14
	movq	%rdx, 80(%rsp)
	movq	%rdi, 72(%rsp)
	movq	%r11, 64(%rsp)
	movq	%rsi, 56(%rsp)
	movl	%r10d, 52(%rsp)
	movq	%rbx, 88(%rsp)
	xorl	%ebx, %ebx
.L79:
	movq	%r14, %rcx
	movq	%r12, %rdx
	leaq	368(%rsp), %rsi
	movq	%r15, %rdi
	call	HvpStagePolicy
	movdqa	.LC3(%rip), %xmm0
	testl	%eax, %eax
	movl	%eax, %r9d
	jne	.L120
	addl	$1, %ebx
	addq	$40, %r14
	cmpl	$3, %ebx
	jne	.L79
	movl	52(%rsp), %r10d
	movq	120(%rsp), %rax
	movq	88(%rsp), %rbx
	movq	72(%rsp), %rdi
	movq	64(%rsp), %r11
	testl	%r10d, %r10d
	je	.L81
	movq	56(%rsp), %r14
	leaq	(%r10,%r10,4), %rsi
	movq	%rax, 88(%rsp)
	movl	%r9d, 72(%rsp)
	movq	80(%rsp), %r13
	leaq	(%r14,%rsi,8), %rsi
	movq	%rdi, 64(%rsp)
	movq	%rsi, 120(%rsp)
	movq	%r11, 56(%rsp)
	movq	%rbx, 80(%rsp)
	movq	%r14, %rbx
	.p2align 4
	.p2align 3
.L90:
	movl	(%rbx), %r8d
	movq	%r13, %rax
	xorl	%edx, %edx
.L85:
	cmpl	(%rax), %r8d
	je	.L121
.L82:
	addl	$1, %edx
	addq	$40, %rax
	cmpl	$3, %edx
	jne	.L85
.L84:
	movq	%rbx, %rcx
	movq	%r12, %rdx
	leaq	368(%rsp), %rsi
	movq	%r15, %rdi
	call	HvpStagePolicy
	movdqa	.LC3(%rip), %xmm0
	testl	%eax, %eax
	jne	.L122
	addq	$40, %rbx
	cmpq	%rbx, 120(%rsp)
	jne	.L90
	movq	88(%rsp), %rax
	movq	80(%rsp), %rbx
	movl	72(%rsp), %r9d
	movq	64(%rsp), %rdi
	movq	56(%rsp), %r11
.L81:
	movl	$-1, %edx
.L92:
	movzbl	(%rax), %ecx
	movl	$8, %r13d
	xorl	%ecx, %edx
	.p2align 5
	.p2align 4
	.p2align 3
.L91:
	movl	%edx, %ecx
	andl	$1, %edx
	negl	%edx
	shrl	%ecx
	andl	$-306674912, %edx
	xorl	%ecx, %edx
	subl	$1, %r13d
	jne	.L91
	addq	$1, %rax
	cmpq	%rdi, %rax
	jne	.L92
	movl	%edx, %r12d
	movaps	%xmm0, 128(%rsp)
	leaq	128(%rsp), %rsi
	leaq	160(%rsp), %rcx
	movaps	%xmm0, 144(%rsp)
	.p2align 4
	.p2align 3
.L96:
	leaq	(%r15,%rbx), %rdx
	movq	%rsi, %rax
	jmp	.L94
	.p2align 5
	.p2align 4,,10
	.p2align 3
.L123:
	addq	$1, %rax
	addq	$1, %rdx
	cmpq	%rcx, %rax
	je	.L95
.L94:
	movzbl	(%rax), %r10d
	cmpb	%r10b, 192(%rdx)
	je	.L123
	addl	$1, %r13d
.L95:
	addq	$32, %rbx
	cmpq	$16384, %rbx
	jne	.L96
	movq	104(%rsp), %rax
	movq	.LC5(%rip), %r14
	movl	%r12d, 152(%rsp)
	movq	%rsi, %rdx
	movdqa	.LC4(%rip), %xmm0
	movl	%r13d, 156(%rsp)
	leaq	188(%rsp), %rsi
	movq	%rax, 144(%rsp)
	movq	96(%rsp), %rax
	movq	%r14, 168(%rsp)
	movaps	%xmm0, 128(%rsp)
	pxor	%xmm0, %xmm0
	movq	%rax, 160(%rsp)
	movl	$-1, %eax
	movaps	%xmm0, 176(%rsp)
.L98:
	movzbl	(%rdx), %ecx
	xorl	%ecx, %eax
	movl	$8, %ecx
	.p2align 5
	.p2align 4
	.p2align 3
.L97:
	movl	%eax, %r8d
	andl	$1, %eax
	negl	%eax
	shrl	%r8d
	andl	$-306674912, %eax
	xorl	%r8d, %eax
	subl	$1, %ecx
	jne	.L97
	addq	$1, %rdx
	cmpq	%rsi, %rdx
	jne	.L98
	movl	$16384, %edx
	movq	%r11, %rsi
	movl	%eax, %ebx
	movl	%r9d, 120(%rsp)
	call	memcpy@PLT
	movq	.LC2(%rip), %rax
	movq	104(%rsp), %rcx
	pxor	%xmm0, %xmm0
	movl	$1, 72(%r15)
	movq	%rax, 64(%r15)
	movq	96(%rsp), %rax
	movl	%ebx, 76(%r15)
	movq	%rcx, 80(%r15)
	movl	%r12d, 88(%r15)
	movl	%r13d, 92(%r15)
	movq	%rax, 96(%r15)
	movq	%r14, 104(%r15)
	movaps	%xmm0, 112(%r15)
#APP
# 414 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
	sfence
# 0 "" 2
#NO_APP
	movl	$1, 8(%r15)
	cmpq	$0, 168(%r15)
	movl	120(%rsp), %r9d
	je	.L99
	xorl	%edx, %edx
	movl	$1283, %esi
	movq	%r15, %rdi
	call	HvpTelemetry.part.0
	movl	120(%rsp), %r9d
.L99:
#APP
# 417 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
	sfence
# 0 "" 2
#NO_APP
	movq	112(%rsp), %rax
	addq	$2, %rax
	movq	%rax, (%r15)
.L67:
	movq	4984(%rsp), %rax
	subq	%fs:40, %rax
	jne	.L124
	leaq	-40(%rbp), %rsp
	movl	%r9d, %eax
	popq	%rbx
	popq	%r12
	popq	%r13
	popq	%r14
	popq	%r15
	popq	%rbp
	ret
	.p2align 4,,10
	.p2align 3
.L121:
	movl	4(%rbx), %r10d
	cmpl	4(%rax), %r10d
	jne	.L82
	leaq	(%rdx,%rdx,4), %rdx
	leaq	128(%rsp), %rsi
	movq	%rbx, %rdi
	movdqu	240(%rsp,%rdx,8), %xmm1
	movq	272(%rsp,%rdx,8), %rax
	movaps	%xmm1, 128(%rsp)
	movdqu	256(%rsp,%rdx,8), %xmm1
	movq	%rax, 160(%rsp)
	movaps	%xmm1, 144(%rsp)
	call	HvpPolicySameMask
	testb	%al, %al
	jne	.L84
	cmpq	$0, 168(%r15)
	je	.L89
	movl	%r10d, %ecx
	movl	%r8d, %edx
	movl	$1285, %esi
	movq	%r15, %rdi
	call	HvpTelemetry.part.0
.L89:
#APP
# 390 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
	sfence
# 0 "" 2
#NO_APP
	movq	112(%rsp), %rax
	movl	$4, %r9d
	addq	$2, %rax
	movq	%rax, (%r15)
	jmp	.L67
.L122:
	cmpq	$0, 168(%r15)
	je	.L89
	movl	4(%rbx), %ecx
	movl	(%rbx), %edx
	movl	$1285, %esi
	movq	%r15, %rdi
	call	HvpTelemetry.part.0
	jmp	.L89
.L119:
	cmpq	$0, 168(%r15)
	je	.L72
	movq	%rax, %rcx
	xorl	%edx, %edx
	movl	$1284, %esi
	movq	%r15, %rdi
	call	HvpTelemetry.part.0
.L72:
	movl	$3, %r9d
	jmp	.L67
.L120:
	cmpq	$0, 168(%r15)
	je	.L89
	movl	%ebx, %r14d
	movl	$1285, %esi
	movq	%r15, %rdi
	leaq	(%r14,%r14,4), %rax
	movl	244(%rsp,%rax,8), %ecx
	movl	240(%rsp,%rax,8), %edx
	call	HvpTelemetry.part.0
	jmp	.L89
.L102:
	movl	$-1, %r9d
	jmp	.L67
.L124:
	call	__stack_chk_fail@PLT
	.size	HvpIdentityPublishConfig, .-HvpIdentityPublishConfig
	.p2align 4
	.globl	HvpIdentityInit
	.type	HvpIdentityInit, @function
HvpIdentityInit:
	endbr64
	pushq	%r12
	pushq	%rbp
	pushq	%rbx
	subq	$256, %rsp
	movq	%fs:40, %rax
	movq	%rax, 248(%rsp)
	xorl	%eax, %eax
	testq	%rdi, %rdi
	je	.L133
	movq	%rsi, %rbp
	testq	%rsi, %rsi
	je	.L133
	movl	%edx, %r12d
	xorl	%esi, %esi
	movl	$32960, %edx
	movq	%rdi, %rbx
	call	memset@PLT
	pxor	%xmm0, %xmm0
	movl	$1024, %eax
	movd	%r12d, %xmm1
	movaps	%xmm0, 0(%rbp)
	movd	%eax, %xmm0
	leaq	32896(%rbp), %rdx
	leaq	128(%rbp), %rax
	movq	$0, 64(%rbp)
	punpckldq	%xmm1, %xmm0
	movq	%xmm0, 16(%rbp)
	pxor	%xmm0, %xmm0
	.p2align 6
	.p2align 4
	.p2align 3
.L127:
	movl	$0, 16(%rax)
	addq	$32, %rax
	movaps	%xmm0, -32(%rax)
	movl	$0, -12(%rax)
	movq	$0, -8(%rax)
	cmpq	%rdx, %rax
	jne	.L127
	movl	%r12d, 12(%rbx)
	movq	%rsp, %rsi
	xorl	%r8d, %r8d
	movl	$1, %ecx
	movq	%rbp, 168(%rbx)
	leaq	128(%rsp), %rdi
	movl	$3, %edx
	leaq	8(%rbx), %r12
	movq	$0, (%rbx)
	movl	$0, 8(%rbx)
	call	HvpMakeTransparentPolicies
	movq	240(%rsp), %rax
	movq	%rbx, %rdi
	movdqa	128(%rsp), %xmm0
	movaps	%xmm0, (%rsp)
	movdqa	144(%rsp), %xmm0
	movq	%rax, 112(%rsp)
	movaps	%xmm0, 16(%rsp)
	movdqa	160(%rsp), %xmm0
	movaps	%xmm0, 32(%rsp)
	movdqa	176(%rsp), %xmm0
	movaps	%xmm0, 48(%rsp)
	movdqa	192(%rsp), %xmm0
	movaps	%xmm0, 64(%rsp)
	movdqa	208(%rsp), %xmm0
	movaps	%xmm0, 80(%rsp)
	movdqa	224(%rsp), %xmm0
	movaps	%xmm0, 96(%rsp)
	call	HvpIdentityPublishConfig
	movl	%eax, %ebp
	testl	%eax, %eax
	jne	.L128
	cmpq	$0, 168(%rbx)
	je	.L125
	movq	80(%rbx), %rcx
	xorl	%edx, %edx
	movl	$1281, %esi
	movq	%rbx, %rdi
	call	HvpTelemetry.part.0
.L125:
	movq	248(%rsp), %rax
	subq	%fs:40, %rax
	jne	.L136
	addq	$256, %rsp
	movl	%ebp, %eax
	popq	%rbx
	popq	%rbp
	popq	%r12
	ret
.L128:
#APP
# 548 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
	sfence
# 0 "" 2
#NO_APP
	xorl	%eax, %eax
	xchgl	(%r12), %eax
#APP
# 550 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
	lfence
# 0 "" 2
#NO_APP
	cmpq	$0, 168(%rbx)
	je	.L125
	xorl	%ecx, %ecx
	xorl	%edx, %edx
	movl	$1289, %esi
	movq	%rbx, %rdi
	call	HvpTelemetry.part.0
	jmp	.L125
.L133:
	movl	$-1, %ebp
	jmp	.L125
.L136:
	call	__stack_chk_fail@PLT
	.size	HvpIdentityInit, .-HvpIdentityInit
	.p2align 4
	.globl	HvpIdentityCpuid
	.type	HvpIdentityCpuid, @function
HvpIdentityCpuid:
	endbr64
	pushq	%rbp
	movq	%rsp, %rbp
	pushq	%r15
	pushq	%r14
	pushq	%r13
	pushq	%r12
	pushq	%rbx
	andq	$-64, %rsp
	subq	$192, %rsp
	movq	%fs:40, %r11
	movq	%r11, 184(%rsp)
	movl	%edx, %r11d
	testq	%rdi, %rdi
	je	.L160
	testq	%rcx, %rcx
	je	.L160
	movl	8(%rdi), %edx
	leaq	8(%rdi), %r9
	cmpl	$1, %edx
	je	.L139
	addq	$1, 136(%rdi)
.L140:
	movl	$1, %eax
.L137:
	movq	184(%rsp), %rdx
	subq	%fs:40, %rdx
	jne	.L168
	leaq	-40(%rbp), %rsp
	popq	%rbx
	popq	%r12
	popq	%r13
	popq	%r14
	popq	%r15
	popq	%rbp
	ret
	.p2align 4,,10
	.p2align 3
.L139:
	movq	(%rdi), %r8
	movl	%esi, %eax
	testb	$1, %r8b
	jne	.L169
	cmpl	$894847304, 64(%rdi)
	jne	.L147
	cmpl	$327682, 68(%rdi)
	jne	.L147
	movl	72(%rdi), %edx
	testb	$1, %dl
	je	.L147
	movq	112(%rdi), %r10
	movq	120(%rdi), %rsi
	movl	%edx, 72(%rsp)
	movl	%r11d, %r15d
	movl	76(%rdi), %r14d
	movl	%eax, %r11d
	movq	%rcx, %r12
	movl	$-1, %edx
	movq	%r10, 112(%rsp)
	leaq	65(%rsp), %rax
	leaq	124(%rsp), %rcx
	movabsq	$1407384368335176, %rbx
	movq	%rbx, 64(%rsp)
	movq	80(%rdi), %rbx
	movl	$0, 76(%rsp)
	movq	%rbx, 80(%rsp)
	movq	88(%rdi), %rbx
	movq	%rsi, 120(%rsp)
	movl	$72, %esi
	movq	%rbx, 88(%rsp)
	movq	96(%rdi), %rbx
	movq	%rbx, 96(%rsp)
	movq	104(%rdi), %rbx
	movq	%rbx, 104(%rsp)
	.p2align 4
	.p2align 3
.L150:
	xorl	%esi, %edx
	movl	$8, %esi
	.p2align 5
	.p2align 4
	.p2align 3
.L148:
	movl	%edx, %r10d
	andl	$1, %edx
	negl	%edx
	shrl	%r10d
	andl	$-306674912, %edx
	xorl	%r10d, %edx
	subl	$1, %esi
	jne	.L148
	cmpq	%rax, %rcx
	je	.L149
	movzbl	(%rax), %esi
	addq	$1, %rax
	jmp	.L150
	.p2align 4,,10
	.p2align 3
.L147:
	addq	$1, 160(%rdi)
	addq	$1, 152(%rdi)
#APP
# 548 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
	sfence
# 0 "" 2
#NO_APP
	xorl	%edx, %edx
	xchgl	(%r9), %edx
#APP
# 550 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
	lfence
# 0 "" 2
#NO_APP
	cmpq	$0, 168(%rdi)
	je	.L158
	xorl	%ecx, %ecx
	xorl	%edx, %edx
	movl	$1289, %esi
	movq	%rdi, 56(%rsp)
	movl	%eax, 36(%rsp)
	movq	%r8, 48(%rsp)
	call	HvpTelemetry.part.0
	movq	56(%rsp), %rdi
	cmpq	$0, 168(%rdi)
	je	.L158
	movq	48(%rsp), %r8
	movl	36(%rsp), %eax
	movl	$1282, %esi
	movq	%r8, %rcx
	movl	%eax, %edx
	movq	%r8, 40(%rsp)
	movl	%eax, 48(%rsp)
	call	HvpTelemetry.part.0
	movq	56(%rsp), %rdi
	cmpq	$0, 168(%rdi)
	je	.L158
	movq	40(%rsp), %rcx
	movl	48(%rsp), %edx
	movl	$1286, %esi
	call	HvpTelemetry.part.0
.L158:
	movl	$2, %eax
	jmp	.L137
	.p2align 4,,10
	.p2align 3
.L169:
	addq	$1, 144(%rdi)
	cmpq	$0, 168(%rdi)
	je	.L140
	movl	%esi, %edx
	movq	%r8, %rcx
	movl	$1287, %esi
	call	HvpTelemetry.part.0
	jmp	.L140
	.p2align 4,,10
	.p2align 3
.L149:
	movl	%r11d, %eax
	movq	%r12, %rcx
	cmpl	%edx, %r14d
	jne	.L147
	movl	%r15d, %edx
	andl	$63, %r11d
	movl	(%r12), %r10d
	movl	4(%r12), %r9d
	sall	$8, %edx
	movl	8(%r12), %esi
	movl	12(%r12), %ebx
	andl	$256, %edx
	orl	%r11d, %edx
	movl	%eax, %r11d
	shrl	$24, %r11d
	andl	$192, %r11d
	orl	%r11d, %edx
	salq	$5, %rdx
	addq	%rdi, %rdx
	movl	16592(%rdx), %r11d
	movl	16576(%rdx), %r14d
	movl	16580(%rdx), %r15d
	movl	16584(%rdx), %r12d
	movl	%r11d, 56(%rsp)
	movl	16596(%rdx), %r11d
	movl	16588(%rdx), %r13d
	movl	%r11d, 48(%rsp)
	movl	16600(%rdx), %r11d
	movl	%r11d, 40(%rsp)
	movl	16604(%rdx), %r11d
	movq	(%rdi), %rdx
	cmpq	%rdx, %r8
	jne	.L156
	movl	8(%rdi), %r8d
	cmpl	$1, %r8d
	jne	.L156
	movl	40(%rsp), %eax
	andl	%r14d, %r10d
	andl	%r12d, %r9d
	andl	56(%rsp), %esi
	orl	%r15d, %r10d
	orl	%r13d, %r9d
	orl	48(%rsp), %esi
	andl	%ebx, %eax
	movl	%r10d, (%rcx)
	orl	%r11d, %eax
	movl	%r9d, 4(%rcx)
	movl	%eax, 12(%rcx)
	xorl	%eax, %eax
	movl	%esi, 8(%rcx)
	addq	$1, 128(%rdi)
	jmp	.L137
	.p2align 4,,10
	.p2align 3
.L156:
	addq	$1, 144(%rdi)
	cmpq	$0, 168(%rdi)
	je	.L140
	movq	%rdx, %rcx
	movl	$1287, %esi
	movl	%eax, %edx
	call	HvpTelemetry.part.0
	jmp	.L140
.L160:
	movl	$-1, %eax
	jmp	.L137
.L168:
	call	__stack_chk_fail@PLT
	.size	HvpIdentityCpuid, .-HvpIdentityCpuid
	.p2align 4
	.globl	HvpIdentityForceNative
	.type	HvpIdentityForceNative, @function
HvpIdentityForceNative:
	endbr64
	testq	%rdi, %rdi
	je	.L170
#APP
# 548 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
	sfence
# 0 "" 2
#NO_APP
	xorl	%eax, %eax
	xchgl	8(%rdi), %eax
#APP
# 550 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
	lfence
# 0 "" 2
#NO_APP
	cmpq	$0, 168(%rdi)
	je	.L170
	xorl	%ecx, %ecx
	xorl	%edx, %edx
	movl	$1289, %esi
	jmp	HvpTelemetry.part.0
	.p2align 4,,10
	.p2align 3
.L170:
	ret
	.size	HvpIdentityForceNative, .-HvpIdentityForceNative
	.p2align 4
	.globl	HvpIdentityAggregateTotals
	.type	HvpIdentityAggregateTotals, @function
HvpIdentityAggregateTotals:
	endbr64
	testq	%rdx, %rdx
	je	.L174
	pxor	%xmm0, %xmm0
	movups	%xmm0, (%rdx)
	movups	%xmm0, 16(%rdx)
	movups	%xmm0, 32(%rdx)
	testq	%rdi, %rdi
	je	.L174
	testl	%esi, %esi
	je	.L174
	movl	%esi, %esi
	leaq	(%rdi,%rsi,8), %rsi
	.p2align 4
	.p2align 3
.L179:
	movq	(%rdi), %rax
	testq	%rax, %rax
	je	.L177
	movdqu	16(%rdx), %xmm0
	movdqu	(%rdx), %xmm1
	paddq	144(%rax), %xmm0
	paddq	128(%rax), %xmm1
	movups	%xmm0, 16(%rdx)
	movups	%xmm1, (%rdx)
	movq	160(%rax), %rcx
	movq	168(%rax), %rax
	addq	%rcx, 32(%rdx)
	testq	%rax, %rax
	je	.L177
	movq	8(%rax), %rax
	addq	%rax, 40(%rdx)
.L177:
	addq	$8, %rdi
	cmpq	%rsi, %rdi
	jne	.L179
.L174:
	ret
	.size	HvpIdentityAggregateTotals, .-HvpIdentityAggregateTotals
	.section	.rodata.cst8,"aM",@progbits,8
	.align 8
.LC0:
	.long	2147483647
	.long	-2147483648
	.set	.LC2,.LC4
	.section	.rodata.cst16,"aM",@progbits,16
	.align 16
.LC3:
	.long	-1
	.long	0
	.long	-1
	.long	0
	.align 16
.LC4:
	.long	894847304
	.long	327682
	.long	1
	.long	0
	.section	.rodata.cst8
	.align 8
.LC5:
	.long	1073741825
	.long	0
	.ident	"GCC: (Ubuntu 15.2.0-16ubuntu1) 15.2.0"
	.section	.note.GNU-stack,"",@progbits
	.section	.note.gnu.property,"a"
	.align 8
	.long	1f - 0f
	.long	4f - 1f
	.long	5
0:
	.string	"GNU"
1:
	.align 8
	.long	0xc0000002
	.long	3f - 2f
2:
	.long	0x3
3:
	.align 8
4:
