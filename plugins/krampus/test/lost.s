# An assembly file is looked at as it is: the warning is at its line.
	.text
	.globl	lost
	.type	lost, @function
lost:
	subq	$8, %rsp
	call	fflush
	xorl	%eax, %eax
	addq	$8, %rsp
	ret
