// Forward jumps over field opcodes that resolve_labels() grows into *_ic
// forms: the short offset was sized from input positions and overflowed
// (youtube base.js, "stack underflow" at compile time).
function f(c) {
    return c ? {k1:"s",k2:"s",k3:"s",k4:"s",k5:"s",k6:"s",k7:"s",k8:"s",
                k9:"s",k10:"s",x:1} : 5;
}
function g(o, c) {
    if (c) { o.a = 1; o.b = 1; o.c = 1; o.d = 1; o.e = 1; o.f = 1; o.g = 1;
             o.h = 1; o.i = 1; o.j = 1; o.k = 1; o.l = 1; o.m = 1; o.n = 1; }
    return o.n === 1 ? 1 : 0;
}
if (f(1).x + f(0) + g({}, 1) + g({}, 0) !== 7)
    throw new Error("nsk_ic_short_jump: wrong result");
