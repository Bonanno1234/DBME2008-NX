#!/usr/bin/env python3
"""
DBME2007-NX Static x86-32 -> C++17 Recompiler (v1.3.0)
Lifts DBME2007.exe (.text 0x00401000..0x0049EFCE) to portable C++17 for Linux & Nintendo Switch (AArch64).
"""
import os, sys, struct
from collections import defaultdict, Counter
from capstone import Cs, CS_ARCH_X86, CS_MODE_32
from capstone.x86 import (
    X86_OP_REG, X86_OP_IMM, X86_OP_MEM,
    X86_REG_EAX, X86_REG_ECX, X86_REG_EDX, X86_REG_EBX,
    X86_REG_ESP, X86_REG_EBP, X86_REG_ESI, X86_REG_EDI,
    X86_REG_AX, X86_REG_CX, X86_REG_DX, X86_REG_BX,
    X86_REG_SP, X86_REG_BP, X86_REG_SI, X86_REG_DI,
    X86_REG_AL, X86_REG_CL, X86_REG_DL, X86_REG_BL,
    X86_REG_AH, X86_REG_CH, X86_REG_DH, X86_REG_BH,
    X86_REG_ST0, X86_REG_ST1, X86_REG_ST2, X86_REG_ST3,
    X86_REG_ST4, X86_REG_ST5, X86_REG_ST6, X86_REG_ST7,
    X86_REG_FS, X86_REG_GS, X86_REG_CS, X86_REG_DS, X86_REG_ES, X86_REG_SS,
)

PE_PATH = "romfs/DBME2008.exe"
ALLEG_PATH = "game_data/ALLEG40.DLL"
ZLIB_PATH = "game_data/zlib.dll"
OUT_DIR = "src/recomp"
NUM_SHARDS = 8

REG32 = {
    X86_REG_EAX: "cpu.eax", X86_REG_ECX: "cpu.ecx", X86_REG_EDX: "cpu.edx", X86_REG_EBX: "cpu.ebx",
    X86_REG_ESP: "cpu.esp", X86_REG_EBP: "cpu.ebp", X86_REG_ESI: "cpu.esi", X86_REG_EDI: "cpu.edi",
}
REG16 = {
    X86_REG_AX: "cpu.eax", X86_REG_CX: "cpu.ecx", X86_REG_DX: "cpu.edx", X86_REG_BX: "cpu.ebx",
    X86_REG_SP: "cpu.esp", X86_REG_BP: "cpu.ebp", X86_REG_SI: "cpu.esi", X86_REG_DI: "cpu.edi",
}
REG8L = {
    X86_REG_AL: "cpu.eax", X86_REG_CL: "cpu.ecx", X86_REG_DL: "cpu.edx", X86_REG_BL: "cpu.ebx",
}
REG8H = {
    X86_REG_AH: "cpu.eax", X86_REG_CH: "cpu.ecx", X86_REG_DH: "cpu.edx", X86_REG_BH: "cpu.ebx",
}
ST_REGS = {
    X86_REG_ST0: 0, X86_REG_ST1: 1, X86_REG_ST2: 2, X86_REG_ST3: 3,
    X86_REG_ST4: 4, X86_REG_ST5: 5, X86_REG_ST6: 6, X86_REG_ST7: 7,
}
SEG_REGS = {X86_REG_FS, X86_REG_GS, X86_REG_CS, X86_REG_DS, X86_REG_ES, X86_REG_SS}

def parse_dll_exports(path):
    with open(path, "rb") as f:
        b = f.read()
    pe = struct.unpack_from("<I", b, 0x3C)[0]
    nsec = struct.unpack_from("<H", b, pe + 6)[0]
    optsz = struct.unpack_from("<H", b, pe + 20)[0]
    opt = pe + 24
    exp_rva, _ = struct.unpack_from("<II", b, opt + 96)
    secs = []
    for i in range(nsec):
        o = opt + optsz + i * 40
        vs, va, rs, rp = struct.unpack_from("<IIII", b, o + 8)
        secs.append((va, vs, rp, rs))
    def r2o(rva):
        for va, vs, rp, rs in secs:
            if va <= rva < va + max(vs, rs): return rp + (rva - va)
        return None
    eoff = r2o(exp_rva)
    _, _, _, _, obase, nfunc, nname, af, an, ao = struct.unpack_from("<IIIIIIIIII", b, eoff)
    ords = {}
    for i in range(nname):
        nrva = struct.unpack_from("<I", b, r2o(an) + i*4)[0]
        oi = struct.unpack_from("<H", b, r2o(ao) + i*2)[0]
        name = b[r2o(nrva):b.index(b'\0', r2o(nrva))].decode('ascii', errors='replace')
        ords[obase + oi] = name
    return ords

def load_pe():
    with open(PE_PATH, "rb") as f:
        pe = f.read()
    pe_off = struct.unpack_from("<I", pe, 0x3C)[0]
    num_sec = struct.unpack_from("<H", pe, pe_off + 6)[0]
    opt_sz = struct.unpack_from("<H", pe, pe_off + 20)[0]
    opt_off = pe_off + 24
    entry_rva = struct.unpack_from("<I", pe, opt_off + 16)[0]
    image_base = struct.unpack_from("<I", pe, opt_off + 28)[0]
    image_size = struct.unpack_from("<I", pe, opt_off + 56)[0]
    imp_rva, _ = struct.unpack_from("<II", pe, opt_off + 96 + 8)
    sec_off = opt_off + opt_sz
    secs = []
    for i in range(num_sec):
        o = sec_off + i * 40
        name = pe[o:o+8].rstrip(b'\0').decode('ascii', errors='replace')
        vs, va, rs, rp, _, _, _, _, ch = struct.unpack_from("<IIIIIIIII", pe, o + 8)
        secs.append((name, va, vs, rp, rs, ch))
    def r2o(rva):
        for _, va, vs, rp, rs, _ in secs:
            if va <= rva < va + max(vs, rs): return rp + (rva - va)
        return None
    def read_cstr(off):
        return pe[off:pe.index(b'\0', off)].decode('ascii', errors='replace')
    alleg_ords = parse_dll_exports(ALLEG_PATH)
    zlib_ords = parse_dll_exports(ZLIB_PATH)
    imports = {}
    off = r2o(imp_rva)
    while True:
        oft, ts, fwd, nrva, ft = struct.unpack_from("<IIIII", pe, off)
        if nrva == 0: break
        dll = read_cstr(r2o(nrva))
        toff = r2o(oft if oft else ft)
        iat_va = image_base + ft
        while True:
            val = struct.unpack_from("<I", pe, toff)[0]
            if val == 0: break
            if val & 0x80000000:
                o = val & 0xFFFF
                if "alleg" in dll.lower(): fn = alleg_ords.get(o, f"ord_{o}")
                elif "zlib" in dll.lower(): fn = zlib_ords.get(o, f"ord_{o}")
                else: fn = f"ord_{o}"
            else:
                fn = read_cstr(r2o(val) + 2)
            imports[iat_va] = (dll, fn)
            toff += 4
            iat_va += 4
        off += 20
    # Build flat image bytes
    img = bytearray(image_size)
    img[:0x1000] = pe[:0x1000]
    for name, va, vs, rp, rs, _ in secs:
        img[va:va+rs] = pe[rp:rp+rs]
    text_sec = [s for s in secs if s[0] == ".text"][0]
    text_va = image_base + text_sec[1]
    text_end = text_va + text_sec[2]
    return img, image_base, image_base + entry_rva, text_va, text_end, secs, imports

def discover_functions(img, image_base, entry_va, text_va, text_end, secs, imports):
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    md.detail = True
    text_bytes = bytes(img[text_va - image_base : text_end - image_base])

    def in_text(va):
        return text_va <= va < text_end

    # Seed set of candidate function starts
    seeds = {entry_va}

    # 1. Scan .rdata and .data for 4-byte aligned pointers into .text
    for name, va, vs, rp, rs, _ in secs:
        if name in (".rdata", ".data"):
            base_off = va
            for off in range(0, rs - 3, 4):
                ptr = struct.unpack_from("<I", img, base_off + off)[0]
                if in_text(ptr):
                    seeds.add(ptr)

    # 2. Scan .text for direct E8 calls and standard prologues (55 8B EC)
    for i in range(len(text_bytes) - 5):
        if text_bytes[i] == 0xE8:
            rel = struct.unpack_from("<i", text_bytes, i + 1)[0]
            tgt = text_va + i + 5 + rel
            if in_text(tgt):
                # Check if target looks like valid code (not mid-padding)
                b0 = text_bytes[tgt - text_va]
                if b0 != 0x00 and b0 != 0xCC:
                    seeds.add(tgt)
        if text_bytes[i] == 0x55 and text_bytes[i+1] == 0x8B and text_bytes[i+2] == 0xEC:
            # Preceded by ret/int3/nop/jmp/padding or at start
            if i == 0 or text_bytes[i-1] in (0xC3, 0xCC, 0x90, 0x00, 0xC2):
                seeds.add(text_va + i)

    # 3. Recursive disassembly from seeds to discover more call targets & code pointers
    # First pass: disassemble each function's CFG
    JCC = {"je","jne","jz","jnz","jl","jle","jg","jge","jb","jbe","ja","jae","js","jns","jo","jno","jp","jnp","jcxz","jecxz","loop","loope","loopne"}

    func_blocks = {}
    queue = sorted(seeds)
    seen_funcs = set()
    # We'll do a clean iterative discovery
    all_func_starts = set(seeds)
    work = list(seeds)

    while work:
        fstart = work.pop()
        if fstart in seen_funcs or not in_text(fstart):
            continue
        seen_funcs.add(fstart)
        # Disassemble CFG of this function
        insns = {}
        bqueue = [fstart]
        visited_bb = set()
        # Cap runaway bogus pointers from .data
        bogus = False
        while bqueue:
            pc = bqueue.pop()
            if pc in visited_bb or not in_text(pc):
                continue
            visited_bb.add(pc)
            while in_text(pc) and pc not in insns:
                off = pc - text_va
                chunk = text_bytes[off : off + 16]
                decoded = list(md.disasm(chunk, pc, count=1))
                if not decoded:
                    bogus = True
                    break
                ins = decoded[0]
                mn = ins.mnemonic
                if mn.startswith("lock "): mn = mn[5:]
                if mn in ("int3", "hlt", "ud2", "in", "out", "insb", "outsb", "cli", "sti", "iret", "iretd", "arpl", "bound", "into", "aaa", "aas", "aam", "aad", "daa", "das", "lds", "les", "salc"):
                    bogus = True
                    break
                insns[pc] = ins
                nxt = pc + ins.size
                # Check for immediate code pointers (e.g. push func_va / mov reg, func_va)
                for op in ins.operands:
                    if op.type == X86_OP_IMM and in_text(op.imm & 0xFFFFFFFF):
                        cand = op.imm & 0xFFFFFFFF
                        if mn in ("push", "mov") and cand not in all_func_starts:
                            # Only if starts with plausible prologue
                            cb = text_bytes[cand - text_va]
                            if cb in (0x55, 0x53, 0x56, 0x57, 0x81, 0x83, 0x8B, 0xA1, 0xB8, 0x33, 0x6A, 0x68, 0xE9):
                                all_func_starts.add(cand)
                                work.append(cand)
                if mn == "call":
                    op = ins.operands[0]
                    if op.type == X86_OP_IMM and in_text(op.imm & 0xFFFFFFFF):
                        tgt = op.imm & 0xFFFFFFFF
                        if tgt not in all_func_starts:
                            all_func_starts.add(tgt)
                            work.append(tgt)
                    pc = nxt
                elif mn == "jmp":
                    op = ins.operands[0]
                    if op.type == X86_OP_IMM and in_text(op.imm & 0xFFFFFFFF):
                        tgt = op.imm & 0xFFFFFFFF
                        # If jumping far to another known function start (tail call), don't inline if already a function
                        if tgt in all_func_starts and tgt != fstart and abs(tgt - fstart) > 0x2000:
                            break
                        bqueue.append(tgt)
                    elif op.type == X86_OP_MEM:
                        # Check for switch jump table: jmp dword ptr [reg*4 + disp]
                        if op.mem.disp and op.mem.scale == 4 and op.mem.base == 0:
                            jt_va = op.mem.disp & 0xFFFFFFFF
                            if image_base <= jt_va < image_base + len(img) - 4:
                                def _valid_jt(tva):
                                    if not (in_text(tva) and fstart <= tva < fstart + 0x4000):
                                        return False
                                    dec = list(md.disasm(text_bytes[tva - text_va : tva - text_va + 16], tva, count=1))
                                    if not dec: return False
                                    m0 = dec[0].mnemonic
                                    if m0.startswith("lock "): m0 = m0[5:]
                                    return m0 not in ("int3", "hlt", "ud2", "in", "out", "insb", "outsb", "cli", "sti", "iret", "iretd", "arpl", "bound", "into", "aaa", "aas", "aam", "aad", "daa", "das", "lds", "les", "salc")
                                for k in range(256):
                                    off_jt = jt_va - image_base + k*4
                                    if off_jt < 0 or off_jt + 4 > len(img): break
                                    tva = struct.unpack_from("<I", img, off_jt)[0]
                                    if _valid_jt(tva):
                                        bqueue.append(tva)
                                    elif k > 0:
                                        break
                                for k in range(-1, -32, -1):
                                    off_jt = jt_va - image_base + k*4
                                    if off_jt < 0 or off_jt + 4 > len(img): break
                                    tva = struct.unpack_from("<I", img, off_jt)[0]
                                    if _valid_jt(tva):
                                        bqueue.append(tva)
                                    else:
                                        break
                        elif op.mem.disp and op.mem.base == 0 and op.mem.index == 0:
                            # jmp [iat_va] -> IAT thunk!
                            pass
                    break
                elif mn in JCC:
                    op = ins.operands[0]
                    if op.type == X86_OP_IMM and in_text(op.imm & 0xFFFFFFFF):
                        bqueue.append(op.imm & 0xFFFFFFFF)
                    bqueue.append(nxt)
                    break
                elif mn in ("ret", "retn", "retf"):
                    break
                else:
                    pc = nxt
                if len(insns) > 12000:
                    break
            if bogus:
                break
        if not bogus and insns:
            func_blocks[fstart] = insns

    print(f"Discovered {len(func_blocks)} valid functions, total {sum(len(v) for v in func_blocks.values())} instructions")
    return func_blocks

def emit_mem_addr(op):
    parts = []
    if op.mem.segment == X86_REG_FS:
        parts.append("cpu.fs_base")
    if op.mem.base != 0:
        parts.append(REG32[op.mem.base])
    if op.mem.index != 0:
        idx = REG32[op.mem.index]
        if op.mem.scale > 1:
            parts.append(f"({idx} * {op.mem.scale}u)")
        else:
            parts.append(idx)
    if op.mem.disp != 0 or not parts:
        d = op.mem.disp & 0xFFFFFFFF
        parts.append(f"0x{d:X}u")
    return "(" + " + ".join(parts) + ")"

def read_op(op, size_override=None):
    sz = size_override or op.size
    if op.type == X86_OP_REG:
        r = op.reg
        if r in REG32: return REG32[r]
        if r in REG16: return f"({REG16[r]} & 0xFFFFu)"
        if r in REG8L: return f"({REG8L[r]} & 0xFFu)"
        if r in REG8H: return f"(({REG8H[r]} >> 8) & 0xFFu)"
        if r in SEG_REGS: return "0u"
        raise ValueError(f"Unknown reg {r}")
    elif op.type == X86_OP_IMM:
        v = op.imm & ((1 << (sz * 8)) - 1) if sz in (1, 2, 4) else (op.imm & 0xFFFFFFFF)
        return f"0x{v:X}u"
    elif op.type == X86_OP_MEM:
        addr = emit_mem_addr(op)
        if sz == 1: return f"cpu.r8({addr})"
        if sz == 2: return f"cpu.r16({addr})"
        if sz == 4: return f"cpu.r32({addr})"
        if sz == 8: return f"cpu.r64({addr})"
        raise ValueError(f"Unsupported mem read size {sz}")
    raise ValueError(f"Unknown op type {op.type}")

def write_op(op, val_expr, size_override=None):
    sz = size_override or op.size
    if op.type == X86_OP_REG:
        r = op.reg
        if r in REG32: return f"{REG32[r]} = ({val_expr});"
        if r in REG16: return f"{REG16[r]} = ({REG16[r]} & 0xFFFF0000u) | (({val_expr}) & 0xFFFFu);"
        if r in REG8L: return f"{REG8L[r]} = ({REG8L[r]} & 0xFFFFFF00u) | (({val_expr}) & 0xFFu);"
        if r in REG8H: return f"{REG8H[r]} = ({REG8H[r]} & 0xFFFF00FFu) | ((({val_expr}) & 0xFFu) << 8);"
        if r in SEG_REGS: return "/* seg write ignored */"
        raise ValueError(f"Unknown reg {r}")
    elif op.type == X86_OP_MEM:
        addr = emit_mem_addr(op)
        if sz == 1: return f"cpu.w8({addr}, {val_expr});"
        if sz == 2: return f"cpu.w16({addr}, {val_expr});"
        if sz == 4: return f"cpu.w32({addr}, {val_expr});"
        if sz == 8: return f"cpu.w64({addr}, {val_expr});"
        raise ValueError(f"Unsupported mem write size {sz}")
    raise ValueError(f"Unknown write op {op.type}")

def cond_expr(cc):
    return {
        "e": "cpu.zf", "z": "cpu.zf",
        "ne": "!cpu.zf", "nz": "!cpu.zf",
        "b": "cpu.cf", "c": "cpu.cf", "nae": "cpu.cf",
        "ae": "!cpu.cf", "nb": "!cpu.cf", "nc": "!cpu.cf",
        "be": "(cpu.cf || cpu.zf)", "na": "(cpu.cf || cpu.zf)",
        "a": "(!cpu.cf && !cpu.zf)", "nbe": "(!cpu.cf && !cpu.zf)",
        "s": "cpu.sf", "ns": "!cpu.sf",
        "o": "cpu.of", "no": "!cpu.of",
        "p": "cpu.pf", "pe": "cpu.pf",
        "np": "!cpu.pf", "po": "!cpu.pf",
        "l": "(cpu.sf != cpu.of)", "nge": "(cpu.sf != cpu.of)",
        "ge": "(cpu.sf == cpu.of)", "nl": "(cpu.sf == cpu.of)",
        "le": "(cpu.zf || (cpu.sf != cpu.of))", "ng": "(cpu.zf || (cpu.sf != cpu.of))",
        "g": "(!cpu.zf && (cpu.sf == cpu.of))", "nle": "(!cpu.zf && (cpu.sf == cpu.of))",
    }[cc]

def sz_bits(sz): return {1: 8, 2: 16, 4: 32}[sz]
def sz_mask(sz): return {1: "0xFFu", 2: "0xFFFFu", 4: "0xFFFFFFFFu"}[sz]
def sz_sign(sz): return {1: "0x80u", 2: "0x8000u", 4: "0x80000000u"}[sz]
def sz_stype(sz): return {1: "int8_t", 2: "int16_t", 4: "int32_t"}[sz]
def sz_utype(sz): return {1: "uint8_t", 2: "uint16_t", 4: "uint32_t"}[sz]

unhandled_counter = Counter()

def lift_insn(ins, fstart, func_addrs, all_funcs, imports, img, image_base, text_va, text_end):
    mn = ins.mnemonic
    if mn.startswith("lock "): mn = mn[5:]
    ops = ins.operands
    pc = ins.address
    nxt = pc + ins.size

    # Handle REP / REPNE prefixes
    if mn.startswith("rep ") or mn.startswith("repe ") or mn.startswith("repz ") or mn.startswith("repne ") or mn.startswith("repnz "):
        pfx, base = mn.split(" ", 1)
        if base == "movsb": return "cpu.rep_movs(1);"
        if base == "movsw": return "cpu.rep_movs(2);"
        if base == "movsd": return "cpu.rep_movs(4);"
        if base == "stosb": return "cpu.rep_stos(1);"
        if base == "stosw": return "cpu.rep_stos(2);"
        if base == "stosd": return "cpu.rep_stos(4);"
        if base == "cmpsb": return f"cpu.rep_cmps(1, {'true' if pfx in ('rep','repe','repz') else 'false'});"
        if base == "cmpsw": return f"cpu.rep_cmps(2, {'true' if pfx in ('rep','repe','repz') else 'false'});"
        if base == "cmpsd": return f"cpu.rep_cmps(4, {'true' if pfx in ('rep','repe','repz') else 'false'});"
        if base == "scasb": return f"cpu.rep_scas(1, {'true' if pfx in ('rep','repe','repz') else 'false'});"
        if base == "scasw": return f"cpu.rep_scas(2, {'true' if pfx in ('rep','repe','repz') else 'false'});"
        if base == "scasd": return f"cpu.rep_scas(4, {'true' if pfx in ('rep','repe','repz') else 'false'});"
        unhandled_counter[mn] += 1
        return f"/* UNHANDLED {mn} */"

    if mn in ("nop", "fnop", "wait", "fwait", "cld", "std", "clc", "stc", "cmc", "pause"):
        if mn == "cld": return "cpu.df = false;"
        if mn == "std": return "cpu.df = true;"
        if mn == "clc": return "cpu.cf = false;"
        if mn == "stc": return "cpu.cf = true;"
        if mn == "cmc": return "cpu.cf = !cpu.cf;"
        return ""

    if mn == "mov":
        return write_op(ops[0], read_op(ops[1], ops[0].size))
    if mn == "movzx":
        return write_op(ops[0], read_op(ops[1]))
    if mn == "movsx":
        src_sz = ops[1].size
        return write_op(ops[0], f"(uint32_t)(int32_t)({sz_stype(src_sz)})({read_op(ops[1])})")
    if mn == "lea":
        return write_op(ops[0], emit_mem_addr(ops[1]))
    if mn == "xchg":
        sz = ops[0].size
        return f"{{ uint32_t _t = {read_op(ops[0])}; {write_op(ops[0], read_op(ops[1]))} {write_op(ops[1], '_t')} }}"
    if mn == "bswap":
        r = read_op(ops[0])
        return write_op(ops[0], f"__builtin_bswap32({r})")
    if mn == "push":
        if ops[0].size == 2:
            return f"cpu.push16({read_op(ops[0])});"
        val = read_op(ops[0], 4) if ops[0].type != X86_OP_IMM else f"0x{(ops[0].imm & 0xFFFFFFFF):X}u"
        return f"cpu.push32({val});"
    if mn == "pop":
        if ops[0].size == 2:
            return write_op(ops[0], "cpu.pop16()")
        return write_op(ops[0], "cpu.pop32()")
    if mn == "pushal" or mn == "pushad":
        return "{ uint32_t _sp = cpu.esp; cpu.push32(cpu.eax); cpu.push32(cpu.ecx); cpu.push32(cpu.edx); cpu.push32(cpu.ebx); cpu.push32(_sp); cpu.push32(cpu.ebp); cpu.push32(cpu.esi); cpu.push32(cpu.edi); }"
    if mn == "popal" or mn == "popad":
        return "{ cpu.edi = cpu.pop32(); cpu.esi = cpu.pop32(); cpu.ebp = cpu.pop32(); cpu.pop32(); cpu.ebx = cpu.pop32(); cpu.edx = cpu.pop32(); cpu.ecx = cpu.pop32(); cpu.eax = cpu.pop32(); }"
    if mn == "pushfd" or mn == "pushf":
        return "cpu.push32(cpu.get_eflags());"
    if mn == "popfd" or mn == "popf":
        return "cpu.set_eflags(cpu.pop32());"
    if mn == "leave":
        return "cpu.esp = cpu.ebp; cpu.ebp = cpu.pop32();"
    if mn == "enter":
        return f"cpu.push32(cpu.ebp); cpu.ebp = cpu.esp; cpu.esp -= 0x{(ops[0].imm & 0xFFFF):X}u;"
    if mn == "cbw":
        return "cpu.eax = (cpu.eax & 0xFFFF0000u) | ((uint16_t)(int16_t)(int8_t)(cpu.eax & 0xFFu));"
    if mn == "cwde":
        return "cpu.eax = (uint32_t)(int32_t)(int16_t)(cpu.eax & 0xFFFFu);"
    if mn == "cwd":
        return "cpu.edx = (cpu.edx & 0xFFFF0000u) | (((cpu.eax & 0x8000u) ? 0xFFFFu : 0u));"
    if mn == "cdq":
        return "cpu.edx = ((int32_t)cpu.eax < 0) ? 0xFFFFFFFFu : 0u;"
    if mn == "lahf":
        return "cpu.eax = (cpu.eax & 0xFFFF00FFu) | ((cpu.get_eflags() & 0xFFu) << 8);"
    if mn == "sahf":
        return "cpu.set_eflags_low((cpu.eax >> 8) & 0xFFu);"

    # String ops without REP
    if mn in ("movsb", "movsw", "movsd"):
        s = {"movsb":1,"movsw":2,"movsd":4}[mn]
        return f"cpu.step_movs({s});"
    if mn in ("stosb", "stosw", "stosd"):
        s = {"stosb":1,"stosw":2,"stosd":4}[mn]
        return f"cpu.step_stos({s});"
    if mn in ("lodsb", "lodsw", "lodsd"):
        s = {"lodsb":1,"lodsw":2,"lodsd":4}[mn]
        return f"cpu.step_lods({s});"
    if mn in ("cmpsb", "cmpsw", "cmpsd"):
        s = {"cmpsb":1,"cmpsw":2,"cmpsd":4}[mn]
        return f"cpu.step_cmps({s});"
    if mn in ("scasb", "scasw", "scasd"):
        s = {"scasb":1,"scasw":2,"scasd":4}[mn]
        return f"cpu.step_scas({s});"

    # ALU binary ops
    if mn in ("add", "adc", "sub", "sbb", "cmp"):
        sz = ops[0].size
        b = sz_bits(sz)
        a = read_op(ops[0])
        v = read_op(ops[1], sz)
        if mn == "add": return f"{{ uint32_t _r = cpu.op_add{b}({a}, {v}); {write_op(ops[0], '_r')} }}"
        if mn == "adc": return f"{{ uint32_t _r = cpu.op_adc{b}({a}, {v}); {write_op(ops[0], '_r')} }}"
        if mn == "sub": return f"{{ uint32_t _r = cpu.op_sub{b}({a}, {v}); {write_op(ops[0], '_r')} }}"
        if mn == "sbb": return f"{{ uint32_t _r = cpu.op_sbb{b}({a}, {v}); {write_op(ops[0], '_r')} }}"
        if mn == "cmp": return f"cpu.op_sub{b}({a}, {v});"

    if mn in ("and", "or", "xor", "test"):
        sz = ops[0].size
        b = sz_bits(sz)
        a = read_op(ops[0])
        v = read_op(ops[1], sz)
        if mn == "and": return f"{{ uint32_t _r = cpu.op_logic{b}(({a}) & ({v})); {write_op(ops[0], '_r')} }}"
        if mn == "or":  return f"{{ uint32_t _r = cpu.op_logic{b}(({a}) | ({v})); {write_op(ops[0], '_r')} }}"
        if mn == "xor": return f"{{ uint32_t _r = cpu.op_logic{b}(({a}) ^ ({v})); {write_op(ops[0], '_r')} }}"
        if mn == "test": return f"cpu.op_logic{b}(({a}) & ({v}));"

    if mn == "inc":
        sz = ops[0].size; b = sz_bits(sz)
        return f"{{ uint32_t _r = cpu.op_inc{b}({read_op(ops[0])}); {write_op(ops[0], '_r')} }}"
    if mn == "dec":
        sz = ops[0].size; b = sz_bits(sz)
        return f"{{ uint32_t _r = cpu.op_dec{b}({read_op(ops[0])}); {write_op(ops[0], '_r')} }}"
    if mn == "neg":
        sz = ops[0].size; b = sz_bits(sz)
        return f"{{ uint32_t _r = cpu.op_sub{b}(0, {read_op(ops[0])}); {write_op(ops[0], '_r')} }}"
    if mn == "not":
        sz = ops[0].size
        return write_op(ops[0], f"(~({read_op(ops[0])})) & {sz_mask(sz)}")

    # Shifts / Rotates
    if mn in ("shl", "sal", "shr", "sar", "rol", "ror", "rcl", "rcr"):
        sz = ops[0].size; b = sz_bits(sz)
        cnt = read_op(ops[1]) if len(ops) > 1 else "1u"
        fn = "shl" if mn == "sal" else mn
        return f"{{ uint32_t _r = cpu.op_{fn}{b}({read_op(ops[0])}, {cnt}); {write_op(ops[0], '_r')} }}"
    if mn in ("shld", "shrd"):
        sz = ops[0].size; b = sz_bits(sz)
        return f"{{ uint32_t _r = cpu.op_{mn}{b}({read_op(ops[0])}, {read_op(ops[1])}, {read_op(ops[2])}); {write_op(ops[0], '_r')} }}"

    # Mul / IMul / Div / IDiv
    if mn == "mul":
        sz = ops[0].size; b = sz_bits(sz)
        return f"cpu.op_mul{b}({read_op(ops[0])});"
    if mn == "imul":
        if len(ops) == 1:
            sz = ops[0].size; b = sz_bits(sz)
            return f"cpu.op_imul1_{b}({read_op(ops[0])});"
        elif len(ops) == 2:
            sz = ops[0].size; b = sz_bits(sz)
            return f"{{ uint32_t _r = cpu.op_imul2_{b}({read_op(ops[0])}, {read_op(ops[1], sz)}); {write_op(ops[0], '_r')} }}"
        else:
            sz = ops[0].size; b = sz_bits(sz)
            return f"{{ uint32_t _r = cpu.op_imul2_{b}({read_op(ops[1])}, {read_op(ops[2], sz)}); {write_op(ops[0], '_r')} }}"
    if mn == "div":
        sz = ops[0].size; b = sz_bits(sz)
        return f"cpu.op_div{b}({read_op(ops[0])});"
    if mn == "idiv":
        sz = ops[0].size; b = sz_bits(sz)
        return f"cpu.op_idiv{b}({read_op(ops[0])});"

    # Bit ops
    if mn in ("bt", "bts", "btr", "btc"):
        sz = ops[0].size; b = sz_bits(sz)
        if ops[0].type == X86_OP_REG:
            v = read_op(ops[0])
            bit = read_op(ops[1])
            code = f"{{ uint32_t _v = {v}, _b = ({bit}) & {b-1}u; cpu.cf = (_v >> _b) & 1u;"
            if mn == "bts": code += f" _v |= (1u << _b); {write_op(ops[0], '_v')}"
            elif mn == "btr": code += f" _v &= ~(1u << _b); {write_op(ops[0], '_v')}"
            elif mn == "btc": code += f" _v ^= (1u << _b); {write_op(ops[0], '_v')}"
            return code + " }"
        else:
            addr = emit_mem_addr(ops[0])
            bit = read_op(ops[1])
            return f"cpu.op_{mn}_mem({addr}, (int32_t)({bit}));"
    if mn == "bsf":
        sz = ops[0].size
        return f"{{ uint32_t _v = {read_op(ops[1])}; cpu.zf = (_v == 0); if (!cpu.zf) {{ {write_op(ops[0], '__builtin_ctz(_v)')} }} }}"
    if mn == "bsr":
        sz = ops[0].size
        return f"{{ uint32_t _v = {read_op(ops[1])}; cpu.zf = (_v == 0); if (!cpu.zf) {{ {write_op(ops[0], '31u - __builtin_clz(_v)')} }} }}"
    if mn == "xadd":
        sz = ops[0].size; b = sz_bits(sz)
        return f"{{ uint32_t _d = {read_op(ops[0])}, _s = {read_op(ops[1])}; uint32_t _r = cpu.op_add{b}(_d, _s); {write_op(ops[0], '_r')} {write_op(ops[1], '_d')} }}"
    if mn == "cmpxchg":
        sz = ops[0].size; b = sz_bits(sz)
        acc = {1:"(cpu.eax & 0xFFu)", 2:"(cpu.eax & 0xFFFFu)", 4:"cpu.eax"}[sz]
        return f"{{ uint32_t _d = {read_op(ops[0])}; cpu.op_sub{b}({acc}, _d); if (cpu.zf) {{ {write_op(ops[0], read_op(ops[1]))} }} else {{ {write_op(ops[0], '_d')} cpu.eax = (cpu.eax & ~{sz_mask(sz)}) | (_d & {sz_mask(sz)}); }} }}"

    # SETcc / CMOVcc
    if mn.startswith("set") and mn[3:] in ("e","z","ne","nz","b","c","nae","ae","nb","nc","be","na","a","nbe","s","ns","o","no","p","pe","np","po","l","nge","ge","nl","le","ng","g","nle"):
        return write_op(ops[0], f"({cond_expr(mn[3:])} ? 1u : 0u)")
    if mn.startswith("cmov") and mn[4:] in ("e","z","ne","nz","b","c","nae","ae","nb","nc","be","na","a","nbe","s","ns","o","no","p","pe","np","po","l","nge","ge","nl","le","ng","g","nle"):
        return f"if ({cond_expr(mn[4:])}) {{ {write_op(ops[0], read_op(ops[1]))} }}"

    # Control flow: Jcc, JMP, CALL, RET
    if mn in ("je","jz","jne","jnz","jb","jc","jnae","jae","jnb","jnc","jbe","jna","ja","jnbe","js","jns","jo","jno","jp","jpe","jnp","jpo","jl","jnge","jge","jnl","jle","jng","jg","jnle"):
        tgt = ops[0].imm & 0xFFFFFFFF
        cc = cond_expr(mn[1:])
        wd = f"cpu.watchdog_tick(0x{ins.address:08X}u); " if ins.address == 0x00482B60 else ""
        if tgt in func_addrs:
            return f"if ({cc}) {{ {wd} goto L_{tgt:08X}; }}"
        elif tgt in all_funcs:
            return f"if ({cc}) {{ sub_{tgt:08X}(cpu); return; }}"
        else:
            return f"if ({cc}) {{ dispatch_call(cpu, 0x{tgt:08X}u); return; }}"

    if mn == "jecxz" or mn == "jcxz":
        tgt = ops[0].imm & 0xFFFFFFFF
        cond = "(cpu.ecx == 0)" if mn == "jecxz" else "((cpu.ecx & 0xFFFFu) == 0)"
        if tgt in func_addrs: return f"if ({cond}) goto L_{tgt:08X};"
        return f"if ({cond}) {{ dispatch_call(cpu, 0x{tgt:08X}u); return; }}"

    if mn in ("loop", "loope", "loopne"):
        tgt = ops[0].imm & 0xFFFFFFFF
        extra = "" if mn == "loop" else (" && cpu.zf" if mn == "loope" else " && !cpu.zf")
        return f"if (--cpu.ecx != 0{extra}) {{ if (++cpu.loop_ticks >= 20000000u) cpu.watchdog_tick(0x{pc:08X}u); goto L_{tgt:08X}; }}"

    if mn == "jmp":
        op = ops[0]
        if op.type == X86_OP_IMM:
            tgt = op.imm & 0xFFFFFFFF
            wd = f"cpu.watchdog_tick(0x{ins.address:08X}u); " if ins.address == 0x00482B60 else ""
            if tgt in func_addrs:
                return f"{wd} goto L_{tgt:08X};"
            elif tgt in all_funcs:
                return f"sub_{tgt:08X}(cpu); return;"
            else:
                return f"dispatch_call(cpu, 0x{tgt:08X}u); return;"
        else:
            # Check switch jump table inside this function
            target_expr = read_op(op, 4)
            cases = []
            if op.type == X86_OP_MEM and op.mem.disp and op.mem.scale == 4 and op.mem.base == 0:
                jt_va = op.mem.disp & 0xFFFFFFFF
                if image_base <= jt_va < image_base + len(img) - 4:
                    seen_c = set()
                    for k in range(256):
                        off_jt = jt_va - image_base + k*4
                        if off_jt < 0 or off_jt + 4 > len(img): break
                        tva = struct.unpack_from("<I", img, off_jt)[0]
                        if tva in func_addrs:
                            if tva not in seen_c:
                                seen_c.add(tva)
                                cases.append(f"case 0x{tva:08X}u: goto L_{tva:08X};")
                        elif k > 0:
                            break
                    for k in range(-1, -32, -1):
                        off_jt = jt_va - image_base + k*4
                        if off_jt < 0 or off_jt + 4 > len(img): break
                        tva = struct.unpack_from("<I", img, off_jt)[0]
                        if tva in func_addrs:
                            if tva not in seen_c:
                                seen_c.add(tva)
                                cases.append(f"case 0x{tva:08X}u: goto L_{tva:08X};")
                        else:
                            break
            if cases:
                return f"{{ uint32_t _jt = {target_expr}; switch (_jt) {{ {' '.join(cases)} default: dispatch_call(cpu, _jt); return; }} }}"
            return f"dispatch_call(cpu, {target_expr}); return;"

    if mn == "call":
        op = ops[0]
        if op.type == X86_OP_IMM:
            tgt = op.imm & 0xFFFFFFFF
            if tgt in all_funcs:
                return f"cpu.push32(0x{nxt:08X}u); sub_{tgt:08X}(cpu);"
            else:
                return f"cpu.push32(0x{nxt:08X}u); dispatch_call(cpu, 0x{tgt:08X}u);"
        else:
            # Check direct IAT call [0x0049Fxxx]
            if op.type == X86_OP_MEM and op.mem.base == 0 and op.mem.index == 0 and (op.mem.disp & 0xFFFFFFFF) in imports:
                iat_va = op.mem.disp & 0xFFFFFFFF
                return f"cpu.push32(0x{nxt:08X}u); dispatch_call(cpu, cpu.r32(0x{iat_va:08X}u));"
            return f"{{ uint32_t _ct = {read_op(op, 4)}; cpu.push32(0x{nxt:08X}u); dispatch_call(cpu, _ct); }}"

    if mn in ("ret", "retn"):
        if ops:
            imm = ops[0].imm & 0xFFFF
            return f"cpu.esp += {4 + imm}u; return;"
        return "cpu.esp += 4u; return;"

    # ======================== x87 FPU ========================
    def fpu_read_mem(op):
        addr = emit_mem_addr(op)
        if op.size == 4: return f"(double)cpu.rf32({addr})"
        if op.size == 8: return f"cpu.rf64({addr})"
        if op.size == 10: return f"cpu.rf80({addr})"
        return f"(double)cpu.rf32({addr})"

    def fpu_read_int(op):
        addr = emit_mem_addr(op)
        if op.size == 2: return f"(double)(int16_t)cpu.r16({addr})"
        if op.size == 4: return f"(double)(int32_t)cpu.r32({addr})"
        if op.size == 8: return f"(double)(int64_t)cpu.r64({addr})"
        return f"(double)(int32_t)cpu.r32({addr})"

    if mn == "fld":
        if ops[0].type == X86_OP_REG: return f"cpu.fpu_push(cpu.st({ST_REGS[ops[0].reg]}));"
        return f"cpu.fpu_push({fpu_read_mem(ops[0])});"
    if mn == "fild":
        return f"cpu.fpu_push({fpu_read_int(ops[0])});"
    if mn == "fldz": return "cpu.fpu_push(0.0);"
    if mn == "fld1": return "cpu.fpu_push(1.0);"
    if mn == "fldpi": return "cpu.fpu_push(3.14159265358979323846);"
    if mn == "fldl2e": return "cpu.fpu_push(1.44269504088896340736);"
    if mn == "fldl2t": return "cpu.fpu_push(3.32192809488736234787);"
    if mn == "fldlg2": return "cpu.fpu_push(0.30102999566398119521);"
    if mn == "fldln2": return "cpu.fpu_push(0.69314718055994530942);"

    if mn in ("fst", "fstp"):
        pop = (mn == "fstp")
        if ops[0].type == X86_OP_REG:
            idx = ST_REGS[ops[0].reg]
            if pop: return f"cpu.st({idx}) = cpu.st(0); cpu.fpu_pop();"
            return f"cpu.st({idx}) = cpu.st(0);"
        addr = emit_mem_addr(ops[0])
        if ops[0].size == 4: w = f"cpu.wf32({addr}, (float)cpu.st(0));"
        elif ops[0].size == 8: w = f"cpu.wf64({addr}, cpu.st(0));"
        else: w = f"cpu.wf80({addr}, cpu.st(0));"
        return w + (" cpu.fpu_pop();" if pop else "")

    if mn in ("fist", "fistp", "fisttp"):
        pop = mn in ("fistp", "fisttp")
        trunc = (mn == "fisttp")
        addr = emit_mem_addr(ops[0])
        rnd = "cpu.fpu_trunc(cpu.st(0))" if trunc else "cpu.fpu_round(cpu.st(0))"
        if ops[0].size == 2: w = f"cpu.w16({addr}, (uint16_t)(int16_t){rnd});"
        elif ops[0].size == 4: w = f"cpu.w32({addr}, (uint32_t)(int32_t){rnd});"
        else: w = f"cpu.w64({addr}, (uint64_t){rnd});"
        return w + (" cpu.fpu_pop();" if pop else "")

    if mn == "fxch":
        idx = ST_REGS[ops[1].reg] if len(ops) >= 2 else (ST_REGS[ops[0].reg] if ops else 1)
        return f"{{ double _t = cpu.st(0); cpu.st(0) = cpu.st({idx}); cpu.st({idx}) = _t; }}"
    if mn == "fchs": return "cpu.st(0) = -cpu.st(0);"
    if mn == "fabs": return "cpu.st(0) = std::fabs(cpu.st(0));"
    if mn == "fsqrt": return "cpu.st(0) = std::sqrt(cpu.st(0));"
    if mn == "fsin": return "cpu.st(0) = std::sin(cpu.st(0));"
    if mn == "fcos": return "cpu.st(0) = std::cos(cpu.st(0));"
    if mn == "fsincos": return "{ double _a = cpu.st(0); cpu.st(0) = std::sin(_a); cpu.fpu_push(std::cos(_a)); }"
    if mn == "fptan": return "{ double _a = cpu.st(0); cpu.st(0) = std::tan(_a); cpu.fpu_push(1.0); }"
    if mn == "fpatan": return "{ double _y = cpu.st(1), _x = cpu.st(0); cpu.fpu_pop(); cpu.st(0) = std::atan2(_y, _x); }"
    if mn == "f2xm1": return "cpu.st(0) = std::exp2(cpu.st(0)) - 1.0;"
    if mn == "fyl2x": return "{ double _y = cpu.st(1), _x = cpu.st(0); cpu.fpu_pop(); cpu.st(0) = _y * std::log2(_x); }"
    if mn == "fyl2xp1": return "{ double _y = cpu.st(1), _x = cpu.st(0); cpu.fpu_pop(); cpu.st(0) = _y * std::log2(_x + 1.0); }"
    if mn == "fscale": return "cpu.st(0) = std::ldexp(cpu.st(0), (int)std::trunc(cpu.st(1)));"
    if mn == "frndint": return "cpu.st(0) = (double)cpu.fpu_round(cpu.st(0));"
    if mn in ("fprem", "fprem1"): return "cpu.st(0) = std::fmod(cpu.st(0), cpu.st(1)); cpu.fpu_sw &= ~0x0400u;"
    if mn == "ftst": return "cpu.fpu_cmp(cpu.st(0), 0.0);"
    if mn == "fxam": return "cpu.fpu_fxam();"
    if mn in ("finit", "fninit"): return "cpu.fpu_init();"
    if mn in ("fclex", "fnclex"): return "cpu.fpu_sw &= 0xFF00u;"
    if mn in ("fstcw", "fnstcw"): return f"cpu.w16({emit_mem_addr(ops[0])}, cpu.fpu_cw);"
    if mn == "fldcw": return f"cpu.fpu_cw = cpu.r16({emit_mem_addr(ops[0])});"
    if mn in ("fstsw", "fnstsw"):
        if ops[0].type == X86_OP_REG: return write_op(ops[0], "cpu.fpu_get_sw()")
        return f"cpu.w16({emit_mem_addr(ops[0])}, cpu.fpu_get_sw());"
    if mn == "ffree": return ""

    # FPU binary arithmetic
    if mn in ("fadd","faddp","fmul","fmulp","fsub","fsubp","fsubr","fsubrp","fdiv","fdivp","fdivr","fdivrp"):
        pop = mn.endswith("p")
        base = mn[:-1] if pop else mn
        if len(ops) == 0:
            # Implicit st(1), st(0) with pop
            if base == "fadd":  return "cpu.st(1) = cpu.st(1) + cpu.st(0); cpu.fpu_pop();"
            if base == "fmul":  return "cpu.st(1) = cpu.st(1) * cpu.st(0); cpu.fpu_pop();"
            if base == "fsub":  return "cpu.st(1) = cpu.st(1) - cpu.st(0); cpu.fpu_pop();"
            if base == "fsubr": return "cpu.st(1) = cpu.st(0) - cpu.st(1); cpu.fpu_pop();"
            if base == "fdiv":  return "cpu.st(1) = cpu.st(1) / cpu.st(0); cpu.fpu_pop();"
            if base == "fdivr": return "cpu.st(1) = cpu.st(0) / cpu.st(1); cpu.fpu_pop();"
        elif len(ops) == 1:
            if ops[0].type == X86_OP_MEM:
                v = fpu_read_mem(ops[0])
                if base == "fadd":  return f"cpu.st(0) += {v};"
                if base == "fmul":  return f"cpu.st(0) *= {v};"
                if base == "fsub":  return f"cpu.st(0) -= {v};"
                if base == "fsubr": return f"cpu.st(0) = {v} - cpu.st(0);"
                if base == "fdiv":  return f"cpu.st(0) /= {v};"
                if base == "fdivr": return f"cpu.st(0) = {v} / cpu.st(0);"
            else:
                i = ST_REGS[ops[0].reg]
                if pop:
                    if base == "fadd":  return f"cpu.st({i}) = cpu.st({i}) + cpu.st(0); cpu.fpu_pop();"
                    if base == "fmul":  return f"cpu.st({i}) = cpu.st({i}) * cpu.st(0); cpu.fpu_pop();"
                    if base == "fsub":  return f"cpu.st({i}) = cpu.st({i}) - cpu.st(0); cpu.fpu_pop();"
                    if base == "fsubr": return f"cpu.st({i}) = cpu.st(0) - cpu.st({i}); cpu.fpu_pop();"
                    if base == "fdiv":  return f"cpu.st({i}) = cpu.st({i}) / cpu.st(0); cpu.fpu_pop();"
                    if base == "fdivr": return f"cpu.st({i}) = cpu.st(0) / cpu.st({i}); cpu.fpu_pop();"
                else:
                    if base == "fadd":  return f"cpu.st(0) = cpu.st(0) + cpu.st({i});"
                    if base == "fmul":  return f"cpu.st(0) = cpu.st(0) * cpu.st({i});"
                    if base == "fsub":  return f"cpu.st(0) = cpu.st(0) - cpu.st({i});"
                    if base == "fsubr": return f"cpu.st(0) = cpu.st({i}) - cpu.st(0);"
                    if base == "fdiv":  return f"cpu.st(0) = cpu.st(0) / cpu.st({i});"
                    if base == "fdivr": return f"cpu.st(0) = cpu.st({i}) / cpu.st(0);"
        else:
            d = ST_REGS[ops[0].reg]; s = ST_REGS[ops[1].reg]
            p = " cpu.fpu_pop();" if pop else ""
            if base == "fadd":  return f"cpu.st({d}) = cpu.st({d}) + cpu.st({s});{p}"
            if base == "fmul":  return f"cpu.st({d}) = cpu.st({d}) * cpu.st({s});{p}"
            if base == "fsub":  return f"cpu.st({d}) = cpu.st({d}) - cpu.st({s});{p}"
            if base == "fsubr": return f"cpu.st({d}) = cpu.st({s}) - cpu.st({d});{p}"
            if base == "fdiv":  return f"cpu.st({d}) = cpu.st({d}) / cpu.st({s});{p}"
            if base == "fdivr": return f"cpu.st({d}) = cpu.st({s}) / cpu.st({d});{p}"

    if mn in ("fiadd","fimul","fisub","fisubr","fidiv","fidivr"):
        v = fpu_read_int(ops[0])
        if mn == "fiadd":  return f"cpu.st(0) += {v};"
        if mn == "fimul":  return f"cpu.st(0) *= {v};"
        if mn == "fisub":  return f"cpu.st(0) -= {v};"
        if mn == "fisubr": return f"cpu.st(0) = {v} - cpu.st(0);"
        if mn == "fidiv":  return f"cpu.st(0) /= {v};"
        if mn == "fidivr": return f"cpu.st(0) = {v} / cpu.st(0);"

    if mn in ("fcom","fcomp","fcompp","fucom","fucomp","fucompp","ficom","ficomp"):
        pops = 2 if mn.endswith("pp") else (1 if mn.endswith("p") else 0)
        if not ops:
            rhs = "cpu.st(1)"
        elif ops[0].type == X86_OP_REG:
            rhs = f"cpu.st({ST_REGS[ops[0].reg]})"
        elif mn.startswith("fi"):
            rhs = fpu_read_int(ops[0])
        else:
            rhs = fpu_read_mem(ops[0])
        pstr = " cpu.fpu_pop();" * pops
        return f"cpu.fpu_cmp(cpu.st(0), {rhs});{pstr}"

    if mn in ("fcomi","fcomip","fcompi","fucomi","fucomip","fucompi"):
        pops = 1 if ("p" in mn) else 0
        idx = ST_REGS[ops[1].reg] if len(ops) > 1 else (ST_REGS[ops[0].reg] if ops else 1)
        pstr = " cpu.fpu_pop();" * pops
        return f"cpu.fpu_cmpi(cpu.st(0), cpu.st({idx}));{pstr}"

    if mn.startswith("fcmov"):
        fcm = {"fcmovb":"cpu.cf","fcmove":"cpu.zf","fcmovbe":"(cpu.cf||cpu.zf)","fcmovu":"cpu.pf",
               "fcmovnb":"!cpu.cf","fcmovne":"!cpu.zf","fcmovnbe":"(!cpu.cf&&!cpu.zf)","fcmovnu":"!cpu.pf"}[mn]
        idx = ST_REGS[ops[1].reg]
        return f"if ({fcm}) cpu.st(0) = cpu.st({idx});"

    if mn == "rdtsc":
        return "cpu.eax = (uint32_t)(cpu.loop_ticks * 100u); cpu.edx = 0u;"
    if mn == "cpuid":
        return "cpu.eax = 1u; cpu.ebx = 0u; cpu.ecx = 0u; cpu.edx = 0x0383FBFFu;"

    unhandled_counter[mn] += 1
    return f"/* UNHANDLED {mn} {ins.op_str} */"

def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    img, image_base, entry_va, text_va, text_end, secs, imports = load_pe()
    func_blocks = discover_functions(img, image_base, entry_va, text_va, text_end, secs, imports)
    all_funcs = set(func_blocks.keys())
    sorted_funcs = sorted(all_funcs)

    # Emit src/iat_table.h
    with open("src/iat_table.h", "w") as f:
        f.write("#pragma once\n#include <cstdint>\n\n")
        f.write("struct IATEntry { uint32_t va; const char* dll; const char* name; };\n")
        f.write("static const IATEntry kIATTable[] = {\n")
        for va in sorted(imports.keys()):
            dll, fn = imports[va]
            f.write(f'    {{0x{va:08X}u, "{dll}", "{fn}"}},\n')
        f.write("};\n")
        f.write(f"static const int kIATCount = {len(imports)};\n")

    # Emit sharded recomp_0..7.cpp
    shards = [[] for _ in range(NUM_SHARDS)]
    for idx, fva in enumerate(sorted_funcs):
        shards[idx % NUM_SHARDS].append(fva)

    # Declarations header
    with open(os.path.join(OUT_DIR, "recomp_decls.h"), "w") as fh:
        fh.write("#pragma once\n#include \"../cpu.h\"\n\n")
        fh.write("void dispatch_call(CPU& cpu, uint32_t target);\n")
        for fva in sorted_funcs:
            fh.write(f"void sub_{fva:08X}(CPU& cpu);\n")

    for si, fvas in enumerate(shards):
        path = os.path.join(OUT_DIR, f"recomp_{si}.cpp")
        with open(path, "w") as out:
            out.write('#include "recomp_decls.h"\n#include <cmath>\n\n')
            for fva in fvas:
                insns = func_blocks[fva]
                addrs = sorted(insns.keys())
                addr_set = set(addrs)
                out.write(f"void sub_{fva:08X}(CPU& cpu) {{\n")
                if addrs and addrs[0] != fva:
                    out.write(f"    goto L_{fva:08X};\n")
                for a in addrs:
                    ins = insns[a]
                    code = lift_insn(ins, fva, addr_set, all_funcs, imports, img, image_base, text_va, text_end)
                    out.write(f"L_{a:08X}: {code};\n")
                out.write("}\n\n")

    # Emit recomp_table.cpp (binary search table for O(log N) indirect calls!)
    with open(os.path.join(OUT_DIR, "recomp_table.cpp"), "w") as out:
        out.write('#include "recomp_decls.h"\n#include <algorithm>\n\n')
        out.write("struct RecompFuncEntry { uint32_t va; void (*fn)(CPU&); };\n")
        out.write("static const RecompFuncEntry kRecompFuncs[] = {\n")
        for fva in sorted_funcs:
            out.write(f"    {{0x{fva:08X}u, sub_{fva:08X}}},\n")
        out.write("};\n")
        out.write(f"static constexpr int kRecompFuncCount = {len(sorted_funcs)};\n\n")
        out.write("void (*lookup_recomp_func(uint32_t va))(CPU&) {\n")
        out.write("    int lo = 0, hi = kRecompFuncCount - 1;\n")
        out.write("    while (lo <= hi) {\n")
        out.write("        int mid = (lo + hi) >> 1;\n")
        out.write("        uint32_t mva = kRecompFuncs[mid].va;\n")
        out.write("        if (mva == va) return kRecompFuncs[mid].fn;\n")
        out.write("        if (mva < va) lo = mid + 1; else hi = mid - 1;\n")
        out.write("    }\n")
        out.write("    return nullptr;\n")
        out.write("}\n")

    print("Unhandled mnemonics:", dict(unhandled_counter))

if __name__ == "__main__":
    main()
