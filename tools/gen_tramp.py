#!/usr/bin/env python3
"""
Generate POPCNT trampoline data for the game executable.

Scans the .text section for POPCNT instructions (F3 [REX] 0F B8 /r), builds a
register-preserving software-popcount trampoline for every site and emits:

  tramp_blob.bin  - machine code of all trampolines (allocated RWX at runtime)
  tramp_table.h   - table of { rva, cover, blob_off, blob_len, helper_slot,
                              back_slot, orig[16] } records

Requirements: pip install pefile capstone

Usage:
  python tools/gen_tramp.py <path-to-PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe> [output_dir]

The generated files are written to output_dir (default: current directory).
"""
import os
import re
import struct
import sys

import pefile
import capstone
from capstone import x86


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1
    exe_path = sys.argv[1]
    out_dir = sys.argv[2] if len(sys.argv) > 2 else "."
    os.makedirs(out_dir, exist_ok=True)

    pe = pefile.PE(exe_path, fast_load=True)
    data = open(exe_path, "rb").read()
    sec = [x for x in pe.sections if x.Name.startswith(b".text")][0]
    raw = data[sec.PointerToRawData:sec.PointerToRawData + sec.SizeOfRawData]
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = True

    pops = [sec.VirtualAddress + m.start() for m in re.finditer(rb"\xf3[\x40-\x4f]?\x0f\xb8", raw)]

    regnum = {}
    names = ["rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi"]
    for n, nm in enumerate(names):
        regnum[nm] = n
        regnum["e" + nm[1:]] = n
    for n in range(8, 16):
        regnum["r%d" % n] = n
        regnum["r%dd" % n] = n

    def mov_rr(dst, src, is64):
        """Encode `mov dst, src` (opcode 89 /r)."""
        rex = 0
        if is64:
            rex |= 0x08
        if src >= 8:
            rex |= 0x04  # REX.R extends ModRM.reg (src)
        if dst >= 8:
            rex |= 0x01  # REX.B extends ModRM.rm (dst)
        out = bytearray()
        if rex:
            out.append(0x40 | rex)
        out.append(0x89)
        out.append(0xC0 | ((src & 7) << 3) | (dst & 7))
        return bytes(out)

    def mem_load_bytes(ins):
        """Turn `popcnt eax/rax, [mem]` into `mov eax/rax, [mem]` (+24 disp for rsp base)."""
        b = list(ins.bytes)
        assert b[0] == 0xF3
        i = 1
        rex = 0
        if 0x40 <= b[i] <= 0x4F:
            rex = b[i]
            i += 1
        assert b[i] == 0x0F and b[i + 1] == 0xB8, (hex(ins.address), bytes(b))
        i += 2
        rest = bytearray(b[i:])
        modrm = rest[0]
        rest[0] = modrm & 0xC7  # destination register = rax/eax
        w = rex & 0x08
        xb = rex & 0x03
        rex_out = 0x40 | w | xb
        prefix = bytes([rex_out]) if rex_out != 0x40 else b""
        mem = ins.operands[1].mem
        if mem.base == x86.X86_REG_RSP:
            # the trampoline pushes rax, rcx, rdx (24 bytes) before loading the operand
            mod = (modrm >> 6) & 3
            if mod == 1:
                d = struct.unpack("b", bytes([rest[-1]]))[0] + 24
                assert -128 <= d <= 127
                rest[-1] = d & 0xFF
            elif mod == 2:
                d = struct.unpack("<i", bytes(rest[-4:]))[0] + 24
                rest[-4:] = struct.pack("<i", d)
            else:
                raise RuntimeError("unexpected addressing mode for rsp-based POPCNT source")
        return prefix + b"\x8B" + bytes(rest)

    blob = bytearray()
    table = []
    for r in pops:
        off = pe.get_offset_from_rva(r)
        insns = list(md.disasm(data[off:off + 40], r))
        first = insns[0]
        assert first.mnemonic == "popcnt"
        cover = 0
        taken = []
        for ins in insns:
            if cover >= 5:
                break
            taken.append(ins)
            cover += ins.size
        dst_op, src_op = first.operands[0], first.operands[1]
        dst = regnum[first.reg_name(dst_op.reg)]
        is64 = (dst_op.size == 8)

        stub = bytearray()
        stub += b"\x50\x51\x52"  # push rax, rcx, rdx
        if src_op.type == x86.X86_OP_REG:
            src = regnum[first.reg_name(src_op.reg)]
            stub += mov_rr(0, src, is64)  # mov rax/eax, src
        else:
            stub += mem_load_bytes(first)
        # call qword ptr [rip+disp32] -> helper slot
        call_off = len(stub)
        stub += b"\xFF\x15\x00\x00\x00\x00"
        stub += b"\x5A\x59"  # pop rdx; pop rcx
        if dst == 0:
            stub += b"\x48\x83\xC4\x08"  # add rsp, 8 (discard saved old rax)
        else:
            stub += mov_rr(dst, 0, is64)  # mov dst, rax/eax
            stub += b"\x58"               # pop rax
        # relocate the instructions that were overlapped by the 5-byte JMP at the site
        stub += b"".join(bytes(i.bytes) for i in taken[1:])
        jmp_off = len(stub)
        stub += b"\xFF\x25\x00\x00\x00\x00"  # jmp qword ptr [rip+disp32] -> back slot
        while len(stub) % 8:
            stub.append(0xCC)
        helper_slot = len(stub)
        stub += b"\x00" * 8
        back_slot = len(stub)
        stub += b"\x00" * 8
        struct.pack_into("<i", stub, call_off + 2, helper_slot - (call_off + 6))
        struct.pack_into("<i", stub, jmp_off + 2, back_slot - (jmp_off + 6))

        orig = bytes(data[off:off + cover])
        blob_off = len(blob)
        blob += stub
        table.append((r, cover, blob_off, len(stub), helper_slot, back_slot, orig, first.op_str))

    with open(os.path.join(out_dir, "tramp_blob.bin"), "wb") as f:
        f.write(blob)
    with open(os.path.join(out_dir, "tramp_table.h"), "w") as f:
        f.write("// Auto-generated by tools/gen_tramp.py. Do not edit.\n")
        f.write("#pragma once\n#include <stdint.h>\n")
        f.write("typedef struct { uint32_t rva; uint32_t cover; uint32_t blob_off; uint32_t blob_len; "
                "uint32_t helper_slot; uint32_t back_slot; uint8_t orig[16]; } TrampRec;\n")
        f.write("#define TRAMP_BLOB_SIZE %d\n#define TRAMP_REC_COUNT %d\n" % (len(blob), len(table)))
        f.write("static const unsigned char g_tramp_blob[TRAMP_BLOB_SIZE] = {\n")
        for i in range(0, len(blob), 20):
            f.write("  " + ",".join("0x%02X" % b for b in blob[i:i + 20]) + ",\n")
        f.write("};\n")
        f.write("static const TrampRec g_tramp_recs[TRAMP_REC_COUNT] = {\n")
        for r, cov, boff, blen, hs, bs, orig, ops in table:
            origs = ",".join("0x%02X" % b for b in orig) + ",0" * (16 - len(orig))
            f.write("  {0x%Xu, %du, %du, %du, %du, %du, {%s}}, // %s\n" % (r, cov, boff, blen, hs, bs, origs, ops))
        f.write("};\n")
    print("POPCNT sites: %d, trampoline blob: %d bytes" % (len(table), len(blob)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
