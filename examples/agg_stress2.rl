struct Pair { i32 a; i32 b; }
struct Box { Pair p; i32 extra; }
enum MaybePair { Some(Pair), None }

Pair mk(i32 a, i32 b) { Pair { a: a, b: b } }
Pair addp(Pair x, Pair y) { mk(x.a + y.a, x.b + y.b) }
i32 sum(Pair p) { p.a + p.b }

MaybePair somep(Pair p) { MaybePair.Some(p) }
MaybePair nonep() { MaybePair.None }

Pair unwrap_pair(MaybePair v, Pair d) {
    match (v) {
        MaybePair.Some(p) => p,
        MaybePair.None => d,
    }
}

Pair step(Pair p, i32 n) {
    mut Pair cur = p;
    mut i32 i = 0;
    while (i < n) {
        cur = addp(cur, mk(1, 1));
        i = i + 1;
    }
    cur
}

i32 main() {
    mut Pair p = mk(1, 2);
    p = step(p, 3);              // (4,5)
    mut MaybePair m = somep(addp(p, mk(1, 1))); // Some((5,6))
    mut Pair q = unwrap_pair(m, mk(0,0));
    mut MaybePair n = nonep();
    mut Pair r = unwrap_pair(n, mk(10, 10));
    sum(q) + sum(r) + sum(step(mk(0,0), 2)) // 11 + 20 + 4 = 35
}
