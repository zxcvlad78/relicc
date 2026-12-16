extern "C" i32 abs(i32 x);

struct Pair { i32 a; i32 b; }
enum Mode { Add(i32), Mul(i32), Skip }

i32 apply(Mode m, i32 v) {
    match (m) {
        Mode.Add(x) => v + x,
        Mode.Mul(x) => v * x,
        Mode.Skip => v,
    }
}

i32 sum_pair(Pair p) { p.a + p.b }

i32 main() {
    mut Pair p = Pair { a: 3, b: 4 };      // 7
    mut i32 base = sum_pair(p);
    *mut i32 bp = &mut base;
    *bp = *bp + 1;                          // 8

    mut Mode m1 = Mode.Add(10);
    mut Mode m2 = Mode.Mul(2);
    mut Mode m3 = Mode.Skip;

    mut i32 v = apply(m1, base);            // 18
    v = apply(m2, v);                       // 36
    v = apply(m3, v);                       // 36

    v + abs(0 - 6)                          // 42
}
