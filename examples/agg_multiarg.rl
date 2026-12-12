struct Pair { i32 a; i32 b; }

Pair mk(i32 a, i32 b) { Pair { a: a, b: b } }
i32 sum(Pair p) { p.a + p.b }

i32 mix(Pair x, Pair y, Pair z) {
    sum(x) + sum(y) + sum(z)
}

Pair pick(bool b, Pair x, Pair y) {
    if (b) { return x; }
    y
}

i32 main() {
    mut Pair a = mk(1, 2);
    mut Pair b = mk(3, 4);
    mut Pair c = mk(5, 6);
    mut Pair d = pick(sum(a) < sum(b), c, a);
    mix(a, b, d)
}
