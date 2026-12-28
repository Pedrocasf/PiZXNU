@ PiZXNU: where dyld enters a program: argc, argv, envp and Apple's strings lie
@ on the stack.
	.text
	.globl	start
	.align	2
start:
	ldr	r0, [sp]
	add	r1, sp, #4
	add	r2, r1, r0, lsl #2
	add	r2, r2, #4
	bic	sp, sp, #7
	mov	r7, #0
	bl	_main
	bl	_exit
