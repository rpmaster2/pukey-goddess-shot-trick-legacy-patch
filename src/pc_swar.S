.intel_syntax noprefix
.text
.globl pc_swar_asm
# Input:  rax = value to popcount
# Output: rax = number of set bits
# Clobbers: rcx, rdx, flags. Preserves all other registers.
pc_swar_asm:
    mov rdx, rax
    shr rdx, 1
    mov rcx, 0x5555555555555555
    and rdx, rcx
    sub rax, rdx
    mov rdx, rax
    mov rcx, 0x3333333333333333
    and rax, rcx
    shr rdx, 2
    and rdx, rcx
    add rax, rdx
    mov rdx, rax
    shr rdx, 4
    add rax, rdx
    mov rcx, 0x0f0f0f0f0f0f0f0f
    and rax, rcx
    mov rcx, 0x0101010101010101
    imul rax, rcx
    shr rax, 56
    ret
