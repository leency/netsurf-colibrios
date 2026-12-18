#!/usr/bin/env python3
"""Hand-assemble the .wasm fixtures for the WebAssembly binding tests.

No wat2wasm on the host, so the one test module is built byte by byte.
Output: tests/wasm/test{1..6}.wasm and bench.wasm (tests/wasm.html in
the guest uses the same files).

The module exercises every MVP surface: plain math (add, fadd), imports
called back into JS (run -> env.log/env.mul), i64 results (geti64),
linear memory + data segment (poke/peek/memory, "wasm3 says hi" at 16),
memory.grow from inside wasm (grow), and an exported funcref table
holding add (__indirect_function_table).
"""
import os
import struct


def leb(n):
    """unsigned LEB128"""
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def sleb(n):
    """signed LEB128"""
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        done = (n == 0 and not (b & 0x40)) or (n == -1 and (b & 0x40))
        if done:
            out.append(b)
            return bytes(out)
        out.append(b | 0x80)


def vec(items):
    return leb(len(items)) + b"".join(items)


def section(sid, payload):
    return bytes([sid]) + leb(len(payload)) + payload


def name(s):
    b = s.encode()
    return leb(len(b)) + b


def func_type(params, results):
    return b"\x60" + vec([bytes([p]) for p in params]) + \
           vec([bytes([r]) for r in results])


I32, I64, F32, F64 = 0x7F, 0x7E, 0x7D, 0x7C

types = [
    func_type([I32, I32], [I32]),   # 0: add / mul import
    func_type([I32], []),           # 1: log import
    func_type([], [I32]),           # 2: run
    func_type([], [I64]),           # 3: geti64
    func_type([F64, F64], [F64]),   # 4: fadd
    func_type([I32, I32], []),      # 5: poke
    func_type([I32], [I32]),        # 6: peek / grow
]

imports = [
    name("env") + name("log") + b"\x00" + leb(1),
    name("env") + name("mul") + b"\x00" + leb(0),
]

# defined function type indices, in order (func indices 2..8)
func_types = [0, 2, 3, 4, 5, 6, 6]  # add run geti64 fadd poke peek grow

table = b"\x70\x00" + leb(1)             # funcref, min 1, no max
memory = b"\x00" + leb(1)                # min 1 page, no max

exports = [
    name("add") + b"\x00" + leb(2),
    name("run") + b"\x00" + leb(3),
    name("geti64") + b"\x00" + leb(4),
    name("fadd") + b"\x00" + leb(5),
    name("poke") + b"\x00" + leb(6),
    name("peek") + b"\x00" + leb(7),
    name("grow") + b"\x00" + leb(8),
    # Table exported under a MINIFIED name, the way Emscripten emits it
    # (its glue then does wasmExports["Vh"]). The binding must publish it
    # under this name and add the conventional alias.
    name("Vh") + b"\x01" + leb(0),
    name("memory") + b"\x02" + leb(0),
]

elems = [b"\x00" + b"\x41" + sleb(0) + b"\x0b" + vec([leb(2)])]  # table[0]=add


def body(code, locals_=b"\x00"):
    payload = locals_ + code
    return leb(len(payload)) + payload


codes = [
    # add(a,b) = a+b
    body(b"\x20\x00\x20\x01\x6a\x0b"),
    # run() { log(42); return mul(6,7); }
    body(b"\x41" + sleb(42) + b"\x10\x00" +
         b"\x41" + sleb(6) + b"\x41" + sleb(7) + b"\x10\x01\x0b"),
    # geti64() = 0x1122334455667788
    body(b"\x42" + sleb(0x1122334455667788 - (1 << 64)) + b"\x0b"),
    # fadd(a,b) = a+b
    body(b"\x20\x00\x20\x01\xa0\x0b"),
    # poke(addr, val): store8
    body(b"\x20\x00\x20\x01\x3a\x00\x00\x0b"),
    # peek(addr): load8_u
    body(b"\x20\x00\x2d\x00\x00\x0b"),
    # grow(pages): memory.grow
    body(b"\x20\x00\x40\x00\x0b"),
]

data = [b"\x00" + b"\x41" + sleb(16) + b"\x0b" +
        (lambda b: leb(len(b)) + b)(b"wasm3 says hi\x00")]

module = (
    b"\x00asm" + struct.pack("<I", 1) +
    section(1, vec(types)) +
    section(2, vec(imports)) +
    section(3, vec([leb(t) for t in func_types])) +
    section(4, vec([table])) +
    section(5, vec([memory])) +
    section(7, vec(exports)) +
    section(9, vec(elems)) +
    section(10, vec(codes)) +
    section(11, vec(data))
)

out = os.path.join(os.path.dirname(__file__), "..", "tests", "wasm",
                   "test1.wasm")
os.makedirs(os.path.dirname(out), exist_ok=True)
with open(out, "wb") as f:
    f.write(module)
print("wrote %s (%d bytes)" % (out, len(module)))


# ---------------------------------------------------------------------------
# test2.wasm -- IMPORTED memory, the shape Emscripten emits by default
# (-sIMPORTED_MEMORY): the JS side creates WebAssembly.Memory, builds its
# HEAP views over it before instantiation, and the module imports it as
# "a"."a". Also carries a data segment, so the writes wasm3 makes while
# loading have to land in the page's own buffer.
# ---------------------------------------------------------------------------

types2 = [
    func_type([I32, I32], []),      # 0: poke
    func_type([I32], [I32]),        # 1: peek / grow
    func_type([], [I32]),           # 2: pagecount
]

imports2 = [
    # memory a.a : min 1 page, max 4
    name("a") + name("a") + b"\x02" + b"\x01" + leb(1) + leb(4),
]

func_types2 = [0, 1, 2]             # poke peek pagecount

exports2 = [
    name("poke") + b"\x00" + leb(0),
    name("peek") + b"\x00" + leb(1),
    name("pagecount") + b"\x00" + leb(2),
]

codes2 = [
    body(b"\x20\x00\x20\x01\x3a\x00\x00\x0b"),          # poke: store8
    body(b"\x20\x00\x2d\x00\x00\x0b"),                  # peek: load8_u
    body(b"\x3f\x00\x0b"),                              # memory.size
]

data2 = [b"\x00" + b"\x41" + sleb(32) + b"\x0b" +
         (lambda b: leb(len(b)) + b)(b"imported!\x00")]

module2 = (
    b"\x00asm" + struct.pack("<I", 1) +
    section(1, vec(types2)) +
    section(2, vec(imports2)) +
    section(3, vec([leb(t) for t in func_types2])) +
    section(7, vec(exports2)) +
    section(10, vec(codes2)) +
    section(11, vec(data2))
)

out2 = os.path.join(os.path.dirname(__file__), "..", "tests", "wasm",
                    "test2.wasm")
with open(out2, "wb") as f:
    f.write(module2)
print("wrote %s (%d bytes)" % (out2, len(module2)))


# ---------------------------------------------------------------------------
# test3.wasm -- IMPORTED TABLE, the shape a wasm JIT uses (v86's recompiler).
# The module imports env.__indirect_function_table, drops one of its own
# functions into it through an element segment, and calls through it with
# call_indirect. It also owns and exports a memory, so test4 below can
# import that same memory the way v86's JIT modules import the main
# module's.
#
# wasm3 upstream did not even consume the bytes of a table import, so this
# fixture used to misparse the whole import section.
# ---------------------------------------------------------------------------

types4 = [
    func_type([I32], [I32]),        # 0: dbl, and the call_indirect type
    func_type([I32, I32], [I32]),   # 1: callit(slot, arg)
    func_type([I32, I32], []),      # 2: poke
]

# table env.__indirect_function_table : funcref, min 4, no max
imports4 = [
    name("env") + name("__indirect_function_table") +
    b"\x01" + b"\x70" + b"\x00" + leb(4),
]

func_types4 = [0, 1, 2]             # dbl callit poke

memory4 = b"\x00" + leb(1)           # min 1 page, no max

exports4 = [
    name("dbl") + b"\x00" + leb(0),
    name("callit") + b"\x00" + leb(1),
    name("poke") + b"\x00" + leb(2),
    name("memory") + b"\x02" + leb(0),
]

# table[1] = dbl
elems4 = [b"\x00" + b"\x41" + sleb(1) + b"\x0b" + vec([leb(0)])]

codes4 = [
    # dbl(a) = a + a
    body(b"\x20\x00\x20\x00\x6a\x0b"),
    # callit(slot, arg) = table[slot](arg)
    body(b"\x20\x01" +                   # arg
         b"\x20\x00" +                   # slot
         b"\x11" + leb(0) + b"\x00" +     # call_indirect type 0, table 0
         b"\x0b"),
    # poke(addr, val): store8
    body(b"\x20\x00\x20\x01\x3a\x00\x00\x0b"),
]

module4 = (
    b"\x00asm" + struct.pack("<I", 1) +
    section(1, vec(types4)) +
    section(2, vec(imports4)) +
    section(3, vec([leb(t) for t in func_types4])) +
    section(5, vec([memory4])) +
    section(7, vec(exports4)) +
    section(9, vec(elems4)) +
    section(10, vec(codes4))
)

out4 = os.path.join(os.path.dirname(__file__), "..", "tests", "wasm",
                    "test3.wasm")
with open(out4, "wb") as f:
    f.write(module4)
print("wrote %s (%d bytes)" % (out4, len(module4)))


# ---------------------------------------------------------------------------
# test4.wasm -- a "JIT module": imports someone else's memory as e.m and
# exports one function, exactly what v86's codegen_finalize instantiates
# before doing table.set(idx, instance.exports.f).
#
# f's type is (i32)->i32, byte-identical to test3's type 0, so the two
# modules must intern the SAME IM3FuncType -- call_indirect compares those
# by pointer, which is why every instance shares one M3Environment.
# ---------------------------------------------------------------------------

types5 = [func_type([I32], [I32])]

imports5 = [
    name("e") + name("m") + b"\x02" + b"\x00" + leb(1),   # memory, min 1
]

func_types5 = [0]
exports5 = [name("f") + b"\x00" + leb(0)]

codes5 = [
    # f(a) = a + (u8)mem[100]
    body(b"\x20\x00" +
         b"\x41" + sleb(100) + b"\x2d\x00\x00" +
         b"\x6a\x0b"),
]

module5 = (
    b"\x00asm" + struct.pack("<I", 1) +
    section(1, vec(types5)) +
    section(2, vec(imports5)) +
    section(3, vec([leb(t) for t in func_types5])) +
    section(7, vec(exports5)) +
    section(10, vec(codes5))
)

out5 = os.path.join(os.path.dirname(__file__), "..", "tests", "wasm",
                    "test4.wasm")
with open(out5, "wb") as f:
    f.write(module5)
print("wrote %s (%d bytes)" % (out5, len(module5)))


# ---------------------------------------------------------------------------
# test5.wasm -- imports someone else's memory AND grows it from inside wasm.
# This is the move that corrupted v86: a JIT module sharing the main
# module's memory called memory.grow, realloc moved the region, and only
# the grower's runtime was re-pointed -- the suspended owner kept writing
# through the freed block. ResizeMemory now broadcasts over the share ring.
# ---------------------------------------------------------------------------

types6 = [
    func_type([I32, I32], []),      # 0: poke
    func_type([I32], [I32]),        # 1: peek / grow
    func_type([], [I32]),           # 2: pagecount
]

imports6 = [
    name("e") + name("m") + b"\x02" + b"\x00" + leb(1),   # memory, min 1
]

func_types6 = [0, 1, 1, 2]          # poke peek grow pagecount

exports6 = [
    name("poke") + b"\x00" + leb(0),
    name("peek") + b"\x00" + leb(1),
    name("grow") + b"\x00" + leb(2),
    name("pagecount") + b"\x00" + leb(3),
]

codes6 = [
    body(b"\x20\x00\x20\x01\x3a\x00\x00\x0b"),          # poke: store8
    body(b"\x20\x00\x2d\x00\x00\x0b"),                  # peek: load8_u
    body(b"\x20\x00\x40\x00\x0b"),                       # grow: memory.grow
    body(b"\x3f\x00\x0b"),                                # memory.size
]

module6 = (
    b"\x00asm" + struct.pack("<I", 1) +
    section(1, vec(types6)) +
    section(2, vec(imports6)) +
    section(3, vec([leb(t) for t in func_types6])) +
    section(7, vec(exports6)) +
    section(10, vec(codes6))
)

out6 = os.path.join(os.path.dirname(__file__), "..", "tests", "wasm",
                    "test5.wasm")
with open(out6, "wb") as f:
    f.write(module6)
print("wrote %s (%d bytes)" % (out6, len(module6)))


# ---------------------------------------------------------------------------
# test6.wasm -- RE-ENTRANCY. deep(n) recurses, keeping one live local per
# frame, and at the bottom calls a JS import. If that import calls back into
# the same instance, wasm3 starts the new m3_Call at runtime->stack -- the
# BASE -- so it would write over the slots of every suspended frame. The sum
# deep() returns is a checksum of those locals: garbage in the middle frames
# cannot produce the right answer.
#
# This is v86's shape exactly: its JIT modules import the main module's
# exports as JS functions, so JIT wasm -> JS -> main wasm re-enters a runtime
# that is already executing.
# ---------------------------------------------------------------------------

types7 = [
    func_type([], [I32]),           # 0: cb import
    func_type([I32], [I32]),        # 1: inner / deep
]

imports7 = [
    name("env") + name("cb") + b"\x00" + leb(0),
]

func_types7 = [1, 1]                # inner deep  (func idx 1 and 2)

memory7 = b"\x00" + leb(1)          # min 1 page: something to share, so a
                                    # satellite can attach mid-import

exports7 = [
    name("inner") + b"\x00" + leb(1),
    name("deep") + b"\x00" + leb(2),
    name("memory") + b"\x02" + leb(0),
]

codes7 = [
    # inner(x) = x * 2
    body(b"\x20\x00" + b"\x41" + sleb(2) + b"\x6c" + b"\x0b", b"\x00"),
    # deep(n): if (n == 0) { cb(); cb(); 0 } else { l = n*7; deep(n-1) + l }
    # cb is called TWICE so a test can corrupt state in the first call and
    # observe what the second one does to the still-suspended chain.
    body(b"\x20\x00" + b"\x45" +                       # n == 0
         b"\x04\x7f" +                                  # if (result i32)
         b"\x10" + leb(0) + b"\x1a" +                   # call cb; drop
         b"\x10" + leb(0) + b"\x1a" +                   # call cb; drop
         b"\x41" + sleb(0) +
         b"\x05" +                                       # else
         b"\x20\x00" + b"\x41" + sleb(7) + b"\x6c" +    # n*7
         b"\x21\x01" +                                   # local.set 1
         b"\x20\x00" + b"\x41" + sleb(1) + b"\x6b" +    # n-1
         b"\x10" + leb(2) +                              # call deep
         b"\x20\x01" + b"\x6a" +                        # + local 1
         b"\x0b" +                                       # end if
         b"\x0b",                                        # end func
         b"\x01\x01\x7f"),                              # 1 local i32
]

module7 = (
    b"\x00asm" + struct.pack("<I", 1) +
    section(1, vec(types7)) +
    section(2, vec(imports7)) +
    section(3, vec([leb(t) for t in func_types7])) +
    section(5, vec([memory7])) +
    section(7, vec(exports7)) +
    section(10, vec(codes7))
)

out7 = os.path.join(os.path.dirname(__file__), "..", "tests", "wasm",
                    "test6.wasm")
with open(out7, "wb") as f:
    f.write(module7)
print("wrote %s (%d bytes)" % (out7, len(module7)))


# ---------------------------------------------------------------------------
# bench.wasm -- pure compute for the interpreter-speed measurement:
# fib(n) recursive (call overhead) and a tight i32 loop (dispatch cost).
# ---------------------------------------------------------------------------

types3 = [func_type([I32], [I32])]
func_types3 = [0, 0]
exports3 = [name("fib") + b"\x00" + leb(0),
            name("loop") + b"\x00" + leb(1)]

# fib(n): if (n < 2) return n; return fib(n-1) + fib(n-2);
fib = (b"\x20\x00" + b"\x41" + sleb(2) + b"\x48"          # n < 2 (i32.lt_s)
       + b"\x04\x7f"                                      # if (result i32)
       + b"\x20\x00"                                      #   n
       + b"\x05"                                          # else
       + b"\x20\x00" + b"\x41" + sleb(1) + b"\x6b"        #   n-1
       + b"\x10" + leb(0)                                 #   fib()
       + b"\x20\x00" + b"\x41" + sleb(2) + b"\x6b"        #   n-2
       + b"\x10" + leb(0)                                 #   fib()
       + b"\x6a"                                          #   add
       + b"\x0b"                                          # end if
       + b"\x0b")                                         # end func

# loop(n): var a=0; while (n) { a += n; n--; } return a;
loop = (b"\x01\x01\x7f"                                    # 1 local i32 (a)
        + b"\x02\x40"                                      # block
        + b"\x03\x40"                                      #   loop
        + b"\x20\x00" + b"\x45" + b"\x0d\x01"              #     if !n br 1
        + b"\x20\x01" + b"\x20\x00" + b"\x6a" + b"\x21\x01"  #   a += n
        + b"\x20\x00" + b"\x41" + sleb(1) + b"\x6b" + b"\x21\x00"  # n--
        + b"\x0c\x00"                                      #     br 0
        + b"\x0b"                                          #   end loop
        + b"\x0b"                                          # end block
        + b"\x20\x01"                                      # return a
        + b"\x0b")

codes3 = [body(fib), body(loop, b"")]

module3 = (
    b"\x00asm" + struct.pack("<I", 1) +
    section(1, vec(types3)) +
    section(3, vec([leb(t) for t in func_types3])) +
    section(7, vec(exports3)) +
    section(10, vec(codes3))
)

out3 = os.path.join(os.path.dirname(__file__), "..", "tests", "wasm",
                    "bench.wasm")
with open(out3, "wb") as f:
    f.write(module3)
print("wrote %s (%d bytes)" % (out3, len(module3)))


# ---------------------------------------------------------------------------
# test7.wasm -- MULTI-VALUE. An exported function with two results, a block
# that both takes and returns two values, and imports that return two and
# three values (mixed types), which is the case the binding's raw-import
# signature has to spell out in full.
# ---------------------------------------------------------------------------

types8 = [
    func_type([I32, I32], [I32, I32]),   # 0: swap, and the block type
    func_type([I32, I32], [I32]),        # 1: diff
    func_type([], [I32, I32]),           # 2: env.pair
    func_type([], [I32]),                # 3: sumpair
    func_type([], [I32, I64, F64]),      # 4: env.mix
    func_type([], [F64]),                # 5: takemix
]

imports8 = [
    name("env") + name("pair") + b"\x00" + leb(2),
    name("env") + name("mix") + b"\x00" + leb(4),
]

func_types8 = [0, 1, 3, 5]               # func indices 2..5

exports8 = [
    name("swap") + b"\x00" + leb(2),
    name("diff") + b"\x00" + leb(3),
    name("sumpair") + b"\x00" + leb(4),
    name("takemix") + b"\x00" + leb(5),
]

codes8 = [
    # swap(a, b) -> (b, a)
    body(b"\x20\x01\x20\x00\x0b"),
    # diff(a, b): push a, b through a (i32,i32)->(i32,i32) block, then sub
    body(b"\x20\x00\x20\x01" +
         b"\x02" + sleb(0) +                            # block (type 0)
         b"\x0b" +                                      # end block
         b"\x6b\x0b"),                                  # i32.sub
    # sumpair() = a + b of what env.pair returned
    body(b"\x10" + leb(0) + b"\x6a\x0b"),
    # takemix(): keep the f64 env.mix returned, drop the i64 and the i32
    body(b"\x10" + leb(1) +                             # call env.mix
         b"\x21\x00" +                                  # local.set 0 (f64)
         b"\x1a\x1a" +                                  # drop i64, drop i32
         b"\x20\x00\x0b",                               # local.get 0
         b"\x01" + leb(1) + bytes([F64])),              # 1 local f64
]

module8 = (
    b"\x00asm" + struct.pack("<I", 1) +
    section(1, vec(types8)) +
    section(2, vec(imports8)) +
    section(3, vec([leb(t) for t in func_types8])) +
    section(7, vec(exports8)) +
    section(10, vec(codes8))
)

out8 = os.path.join(os.path.dirname(__file__), "..", "tests", "wasm",
                    "test7.wasm")
with open(out8, "wb") as f:
    f.write(module8)
print("wrote %s (%d bytes)" % (out8, len(module8)))
