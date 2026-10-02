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
	movabsq	$-9223372034707292161, %rax
	movq	$0, 4(%rdi)
	movq	$0, 12(%rdi)
	movq	$0, 20(%rdi)
	movq	$0, 40(%rdi)
	movq	$0, 48(%rdi)
	movq	$0, 56(%rdi)
	movq	$0, 64(%rdi)
	movq	$0, 72(%rdi)
	movq	$0, 80(%rdi)
	movq	$0, 88(%rdi)
	movl	$0, 36(%rdi)
	movl	$1, (%rdi)
	movl	$-1, 8(%rdi)
	movl	$-1, 16(%rdi)
	movq	%rax, 24(%rdi)
	movl	$-1, 32(%rdi)
	movl	$1073741824, 40(%rdi)
	movl	$1073741825, 52(%rdi)
	movl	$1866683976, 60(%rdi)
	movl	$1447585138, 68(%rdi)
	movl	$1701998403, 76(%rdi)
	movq	$0, 96(%rdi)
	movq	$0, 104(%rdi)
	movq	$0, 112(%rdi)
	movl	$1073741825, 80(%rdi)
	movl	$327682, 92(%rdi)
	ret
	.size	HvpMakeTransparentPolicies, .-HvpMakeTransparentPolicies
	.p2align 4
	.type	HvpStagePolicy, @function
HvpStagePolicy:
	pushq	%rbx
	movq	%rsi, %r9
	subq	$48, %rsp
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
	addq	%rdi, %rax
	movq	%r8, %rdi
	movq	8(%rax), %rsi
	movq	16(%rax), %rcx
	movq	24(%rax), %rdx
	movq	(%rax), %rax
	movq	%rsi, 16(%rsp)
	movq	%rsp, %rsi
	movq	%rax, 8(%rsp)
	movq	%rcx, 24(%rsp)
	movq	%rdx, 32(%rsp)
	call	HvpPolicySameMask
	xorl	$1, %eax
	movzbl	%al, %eax
	sall	$2, %eax
.L17:
	movq	40(%rsp), %rdx
	subq	%fs:40, %rdx
	jne	.L27
	addq	$48, %rsp
	popq	%rbx
	ret
.L26:
	cmpb	$0, (%rdx,%rsi)
	jne	.L28
	leaq	6(%rsi), %rax
	movq	16(%r8), %rbx
	movq	24(%r8), %r11
	salq	$5, %rax
	movq	32(%r8), %r10
	addq	%rax, %rdi
	movq	8(%r8), %rax
	movq	%rbx, 8(%rdi)
	movq	%rax, (%rdi)
	xorl	%eax, %eax
	movq	%r11, 16(%rdi)
	movq	%r10, 24(%rdi)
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
	pushq	%r15
	pushq	%r14
	pushq	%rbx
	andq	$-64, %rsp
	subq	$192, %rsp
	movq	%fs:40, %rax
	movq	%rax, 184(%rsp)
	xorl	%eax, %eax
	testq	%rdi, %rdi
	je	.L51
	movq	(%rdi), %r8
	testb	$1, %r8b
	jne	.L51
	movq	72(%rdi), %rsi
	movq	64(%rdi), %rax
	movabsq	$1407384368335176, %r9
	movq	88(%rdi), %r10
	movq	96(%rdi), %r11
	movq	%rsi, %rbx
	movq	112(%rdi), %rcx
	movq	120(%rdi), %rdx
	movq	%rsi, 8(%rsp)
	movq	80(%rdi), %rsi
	movq	%rax, (%rsp)
	movq	%r10, 24(%rsp)
	movq	%rsi, 16(%rsp)
	movq	%rsi, %r14
	movq	104(%rdi), %rsi
	movq	%r11, 32(%rsp)
	movq	%rsi, 40(%rsp)
	movq	%rcx, 48(%rsp)
	movq	%rdx, 56(%rsp)
	cmpq	%r9, %rax
	je	.L65
.L51:
	xorl	%eax, %eax
.L48:
	movq	184(%rsp), %rdx
	subq	%fs:40, %rdx
	jne	.L66
	leaq	-24(%rbp), %rsp
	popq	%rbx
	popq	%r14
	popq	%r15
	popq	%rbp
	ret
.L65:
	testb	$1, 72(%rdi)
	je	.L51
	movq	%rbx, 72(%rsp)
	movl	76(%rdi), %r15d
	movq	%r14, 80(%rsp)
	movl	88(%rdi), %r9d
	movq	%r10, 88(%rsp)
	movq	%rcx, 112(%rsp)
	movq	%rdx, 120(%rsp)
	movl	$0, 76(%rsp)
	movq	%rax, 64(%rsp)
	movl	$-1, %eax
	movq	%r11, 96(%rsp)
	leaq	124(%rsp), %r11
	movq	%rsi, 104(%rsp)
	leaq	64(%rsp), %rsi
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
	cmpq	%rsi, %r11
	jne	.L53
	cmpl	%r15d, %eax
	jne	.L51
	leaq	16576(%rdi), %rsi
	leaq	32960(%rdi), %r10
	movl	$-1, %eax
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
	cmpq	%r10, %rsi
	jne	.L55
	cmpl	%r9d, %eax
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
	subq	$832, %rsp
	movq	%rcx, 104(%rsp)
	movq	%r8, 96(%rsp)
	movq	%fs:40, %rax
	movq	%rax, 4920(%rsp)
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
	leaq	192(%rsp), %rdx
	leaq	4408(%rsp), %r12
	movl	$64, %ecx
	movq	%rdx, %rdi
	leaq	192(%r15), %r11
	call	HvpMakeTransparentPolicies
	movq	%rbx, %rax
	movq	%r12, %rdi
	rep stosq
	movl	$512, %ecx
	leaq	312(%rsp), %rdi
	rep stosq
	movq	%r11, %rax
	leaq	16576(%r15), %rdi
	movq	%r11, %rcx
	.p2align 5
	.p2align 4
	.p2align 3
.L75:
	movl	$4294967295, %r9d
	addq	$32, %rcx
	movq	%r9, -32(%rcx)
	movq	%r9, -24(%rcx)
	movq	%r9, -16(%rcx)
	movq	%r9, -8(%rcx)
	cmpq	%rdi, %rcx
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
	leaq	312(%rsp), %rsi
	movq	%r15, %rdi
	call	HvpStagePolicy
	movl	%eax, %r9d
	testl	%eax, %eax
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
	leaq	312(%rsp), %rsi
	movq	%r15, %rdi
	call	HvpStagePolicy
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
	movl	$4294967295, %eax
	movl	%edx, %r12d
	leaq	128(%rsp), %rsi
	movq	%rax, 128(%rsp)
	leaq	160(%rsp), %rcx
	movq	%rax, 136(%rsp)
	movq	%rax, 144(%rsp)
	movq	%rax, 152(%rsp)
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
	cmpq	%rax, %rcx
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
	movabsq	$1407384368335176, %rax
	movl	%r12d, 152(%rsp)
	movq	%rsi, %rdx
	leaq	188(%rsp), %rsi
	movq	%rax, 128(%rsp)
	movq	104(%rsp), %rax
	movq	$1, 136(%rsp)
	movq	%rax, 144(%rsp)
	movq	96(%rsp), %rax
	movl	%r13d, 156(%rsp)
	movq	$1073741825, 168(%rsp)
	movq	$0, 176(%rsp)
	movq	$0, 184(%rsp)
	movq	%rax, 160(%rsp)
	movl	$-1, %eax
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
	cmpq	%rdx, %rsi
	jne	.L98
	movl	$16384, %edx
	movq	%r11, %rsi
	movl	%eax, %ebx
	movl	%r9d, 120(%rsp)
	call	memcpy@PLT
	movq	104(%rsp), %rcx
	movl	%ebx, 76(%r15)
	movabsq	$1407384368335176, %rax
	movq	%rax, 64(%r15)
	movq	96(%rsp), %rax
	movl	$1, 72(%r15)
	movq	%rcx, 80(%r15)
	movl	%r12d, 88(%r15)
	movl	%r13d, 92(%r15)
	movq	%rax, 96(%r15)
	movq	$1073741825, 104(%r15)
	movq	$0, 112(%r15)
	movq	$0, 120(%r15)
#APP
# 397 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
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
# 400 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
	sfence
# 0 "" 2
#NO_APP
	movq	112(%rsp), %rax
	addq	$2, %rax
	movq	%rax, (%r15)
.L67:
	movq	4920(%rsp), %rax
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
	leaq	192(%rsp,%rdx,8), %rax
	movq	192(%rsp,%rdx,8), %rdx
	movq	%rdx, 128(%rsp)
	movq	8(%rax), %rdx
	movq	%rdx, 136(%rsp)
	movq	16(%rax), %rdx
	movq	%rdx, 144(%rsp)
	movq	24(%rax), %rdx
	movq	32(%rax), %rax
	movq	%rdx, 152(%rsp)
	movq	%rax, 160(%rsp)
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
# 373 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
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
	movl	196(%rsp,%rax,8), %ecx
	movl	192(%rsp,%rax,8), %edx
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
	movq	%r12, %rax
	movq	$0, 0(%rbp)
	leaq	32896(%rbp), %rdx
	salq	$32, %rax
	movq	$0, 8(%rbp)
	movq	$0, 64(%rbp)
	orb	$4, %ah
	movq	%rax, 16(%rbp)
	leaq	128(%rbp), %rax
	.p2align 6
	.p2align 4
	.p2align 3
.L127:
	movq	$0, (%rax)
	addq	$32, %rax
	movq	$0, -24(%rax)
	movl	$0, -16(%rax)
	movl	$0, -12(%rax)
	movq	$0, -8(%rax)
	cmpq	%rdx, %rax
	jne	.L127
	movq	%rbp, 168(%rbx)
	leaq	128(%rsp), %rdi
	leaq	8(%rsp), %rsi
	xorl	%r8d, %r8d
	movl	%r12d, 12(%rbx)
	movl	$1, %ecx
	movl	$3, %edx
	leaq	8(%rbx), %r12
	movq	$0, (%rbx)
	movl	$0, 8(%rbx)
	call	HvpMakeTransparentPolicies
	movq	128(%rsp), %rax
	movq	%rbx, %rdi
	movq	%rax, 8(%rsp)
	movq	136(%rsp), %rax
	movq	%rax, 16(%rsp)
	movq	144(%rsp), %rax
	movq	%rax, 24(%rsp)
	movq	152(%rsp), %rax
	movq	%rax, 32(%rsp)
	movq	160(%rsp), %rax
	movq	%rax, 40(%rsp)
	movq	168(%rsp), %rax
	movq	%rax, 48(%rsp)
	movq	176(%rsp), %rax
	movq	%rax, 56(%rsp)
	movq	184(%rsp), %rax
	movq	%rax, 64(%rsp)
	movq	192(%rsp), %rax
	movq	%rax, 72(%rsp)
	movq	200(%rsp), %rax
	movq	%rax, 80(%rsp)
	movq	208(%rsp), %rax
	movq	%rax, 88(%rsp)
	movq	216(%rsp), %rax
	movq	%rax, 96(%rsp)
	movq	224(%rsp), %rax
	movq	%rax, 104(%rsp)
	movq	232(%rsp), %rax
	movq	%rax, 112(%rsp)
	movq	240(%rsp), %rax
	movq	%rax, 120(%rsp)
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
# 506 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
	sfence
# 0 "" 2
#NO_APP
	xorl	%eax, %eax
	xchgl	(%r12), %eax
#APP
# 508 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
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
	subq	$256, %rsp
	movq	%fs:40, %rax
	movq	%rax, 248(%rsp)
	xorl	%eax, %eax
	testq	%rdi, %rdi
	je	.L158
	testq	%rcx, %rcx
	je	.L158
	movl	%esi, %r10d
	movl	8(%rdi), %esi
	leaq	8(%rdi), %rbx
	cmpl	$1, %esi
	je	.L139
	addq	$1, 136(%rdi)
.L140:
	movl	$1, %eax
.L137:
	movq	248(%rsp), %rdx
	subq	%fs:40, %rdx
	jne	.L167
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
	testb	$1, %r8b
	jne	.L168
	movq	72(%rdi), %rax
	movq	64(%rdi), %rsi
	movabsq	$1407384368335176, %r14
	movq	104(%rdi), %r11
	movq	120(%rdi), %r9
	movq	%rax, 72(%rsp)
	movq	%rax, %r15
	movq	80(%rdi), %rax
	movq	%rsi, 64(%rsp)
	movq	%rax, 80(%rsp)
	movq	%rax, %r12
	movq	88(%rdi), %rax
	movq	%r11, 104(%rsp)
	movq	%rax, 88(%rsp)
	movq	%rax, %r13
	movq	96(%rdi), %rax
	movq	%r9, 120(%rsp)
	movq	%rax, 56(%rsp)
	movq	%rax, 96(%rsp)
	movq	112(%rdi), %rax
	movq	%rax, 112(%rsp)
	cmpq	%r14, %rsi
	je	.L143
.L146:
	addq	$1, 160(%rdi)
	addq	$1, 152(%rdi)
#APP
# 506 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
	sfence
# 0 "" 2
#NO_APP
	xorl	%edx, %edx
	xchgl	(%rbx), %edx
#APP
# 508 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
	lfence
# 0 "" 2
#NO_APP
	cmpq	$0, 168(%rdi)
	je	.L156
	xorl	%ecx, %ecx
	xorl	%edx, %edx
	movl	$1289, %esi
	movq	%rdi, 56(%rsp)
	movl	%r10d, 36(%rsp)
	movq	%r8, 48(%rsp)
	call	HvpTelemetry.part.0
	movq	56(%rsp), %rdi
	cmpq	$0, 168(%rdi)
	je	.L156
	movq	48(%rsp), %r8
	movl	36(%rsp), %r10d
	movl	$1282, %esi
	movq	%r8, %rcx
	movl	%r10d, %edx
	movq	%r8, 40(%rsp)
	movl	%r10d, 48(%rsp)
	call	HvpTelemetry.part.0
	movq	56(%rsp), %rdi
	cmpq	$0, 168(%rdi)
	je	.L156
	movq	40(%rsp), %rcx
	movl	48(%rsp), %edx
	movl	$1286, %esi
	call	HvpTelemetry.part.0
.L156:
	movl	$2, %eax
	jmp	.L137
	.p2align 4,,10
	.p2align 3
.L143:
	testb	$1, 72(%rdi)
	je	.L146
	movq	%r15, 136(%rsp)
	movl	76(%rdi), %r14d
	movq	%rcx, %r15
	movl	%edx, %ecx
	movq	%rsi, 128(%rsp)
	movq	56(%rsp), %rsi
	leaq	188(%rsp), %rdx
	movq	%r12, 144(%rsp)
	movq	%r13, 152(%rsp)
	movq	%rax, 176(%rsp)
	movq	%r9, 184(%rsp)
	movl	$0, 140(%rsp)
	movq	%rsi, 160(%rsp)
	movl	$-1, %esi
	movq	%r11, 168(%rsp)
	leaq	128(%rsp), %r11
	.p2align 4
	.p2align 3
.L148:
	movzbl	(%r11), %eax
	xorl	%eax, %esi
	movl	$8, %eax
	.p2align 5
	.p2align 4
	.p2align 3
.L147:
	movl	%esi, %r9d
	andl	$1, %esi
	negl	%esi
	shrl	%r9d
	andl	$-306674912, %esi
	xorl	%r9d, %esi
	subl	$1, %eax
	jne	.L147
	addq	$1, %r11
	cmpq	%rdx, %r11
	jne	.L148
	movl	%ecx, %edx
	movq	%r15, %rcx
	cmpl	%esi, %r14d
	jne	.L146
	movl	(%r15), %eax
	movl	8(%r15), %r11d
	movl	%eax, 40(%rsp)
	movl	4(%r15), %eax
	movl	%eax, 48(%rsp)
	movl	12(%r15), %eax
	movl	%eax, 56(%rsp)
	movl	%edx, %eax
	movl	%r10d, %edx
	sall	$8, %eax
	andl	$63, %edx
	andl	$256, %eax
	orl	%edx, %eax
	movl	%r10d, %edx
	shrl	$24, %edx
	andl	$192, %edx
	orl	%edx, %eax
	salq	$5, %rax
	addq	%rdi, %rax
	movl	16576(%rax), %r9d
	movl	16580(%rax), %r13d
	movl	16584(%rax), %esi
	movl	16588(%rax), %r12d
	movl	16592(%rax), %edx
	movl	16596(%rax), %r14d
	movl	16600(%rax), %ebx
	movl	16604(%rax), %r15d
	movq	(%rdi), %rax
	cmpq	%rax, %r8
	jne	.L154
	movl	8(%rdi), %r8d
	cmpl	$1, %r8d
	jne	.L154
	movl	56(%rsp), %eax
	andl	40(%rsp), %r9d
	andl	%r11d, %edx
	andl	48(%rsp), %esi
	orl	%r13d, %r9d
	orl	%r14d, %edx
	andl	%ebx, %eax
	orl	%r12d, %esi
	movl	%r9d, (%rcx)
	orl	%r15d, %eax
	movl	%esi, 4(%rcx)
	movl	%eax, 12(%rcx)
	xorl	%eax, %eax
	movl	%edx, 8(%rcx)
	addq	$1, 128(%rdi)
	jmp	.L137
	.p2align 4,,10
	.p2align 3
.L168:
	addq	$1, 144(%rdi)
	cmpq	$0, 168(%rdi)
	je	.L140
	movq	%r8, %rcx
	movl	%r10d, %edx
	movl	$1287, %esi
	call	HvpTelemetry.part.0
	jmp	.L140
	.p2align 4,,10
	.p2align 3
.L154:
	addq	$1, 144(%rdi)
	cmpq	$0, 168(%rdi)
	je	.L140
	movq	%rax, %rcx
	movl	%r10d, %edx
	movl	$1287, %esi
	call	HvpTelemetry.part.0
	jmp	.L140
.L158:
	movl	$-1, %eax
	jmp	.L137
.L167:
	call	__stack_chk_fail@PLT
	.size	HvpIdentityCpuid, .-HvpIdentityCpuid
	.p2align 4
	.globl	HvpIdentityForceNative
	.type	HvpIdentityForceNative, @function
HvpIdentityForceNative:
	endbr64
	testq	%rdi, %rdi
	je	.L169
#APP
# 506 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
	sfence
# 0 "" 2
#NO_APP
	xorl	%eax, %eax
	xchgl	8(%rdi), %eax
#APP
# 508 "src/hvcore/vmx/sprint5/hv_identity_masking.c" 1
	lfence
# 0 "" 2
#NO_APP
	cmpq	$0, 168(%rdi)
	je	.L169
	xorl	%ecx, %ecx
	xorl	%edx, %edx
	movl	$1289, %esi
	jmp	HvpTelemetry.part.0
	.p2align 4,,10
	.p2align 3
.L169:
	ret
	.size	HvpIdentityForceNative, .-HvpIdentityForceNative
	.p2align 4
	.globl	HvpIdentityAggregateTotals
	.type	HvpIdentityAggregateTotals, @function
HvpIdentityAggregateTotals:
	endbr64
	movq	%rdi, %r8
	testq	%rdx, %rdx
	je	.L173
	leaq	8(%rdx), %rdi
	movq	%rdx, %rcx
	xorl	%eax, %eax
	movq	$0, (%rdx)
	andq	$-8, %rdi
	movq	$0, 40(%rdx)
	subq	%rdi, %rcx
	addl	$48, %ecx
	shrl	$3, %ecx
	rep stosq
	testq	%r8, %r8
	je	.L173
	testl	%esi, %esi
	je	.L173
	movl	%esi, %esi
	movq	%r8, %rcx
	leaq	(%r8,%rsi,8), %rdi
	.p2align 4
	.p2align 3
.L178:
	movq	(%rcx), %rax
	testq	%rax, %rax
	je	.L176
	movq	128(%rax), %rsi
	addq	%rsi, (%rdx)
	movq	136(%rax), %rsi
	addq	%rsi, 8(%rdx)
	movq	144(%rax), %rsi
	addq	%rsi, 16(%rdx)
	movq	152(%rax), %rsi
	addq	%rsi, 24(%rdx)
	movq	160(%rax), %rsi
	movq	168(%rax), %rax
	addq	%rsi, 32(%rdx)
	testq	%rax, %rax
	je	.L176
	movq	8(%rax), %rax
	addq	%rax, 40(%rdx)
.L176:
	addq	$8, %rcx
	cmpq	%rdi, %rcx
	jne	.L178
.L173:
	ret
	.size	HvpIdentityAggregateTotals, .-HvpIdentityAggregateTotals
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
