struct Pair { i32 a; i32 b; }
struct Box { Pair p; i32 extra; }

Pair mkpair(i32 a, i32 b) { Pair { a: a, b: b } }
Box mkbox(Pair p, i32 e) { Box { p: p, extra: e } }
i32 sump(Pair p) { p.a + p.b }
i32 sumb(Box b) { sump(b.p) + b.extra }

Box addbox(Box x, Box y) {
    mkbox(mkpair(x.p.a + y.p.a, x.p.b + y.p.b), x.extra + y.extra)
}

i32 main() {
    mut Box b = mkbox(Pair { a: 2, b: 3 }, 4);   // 9
    mut Box c = mkbox(mkpair(1, 1), 1);           // 3
    mut Box d = addbox(b, c);                      // (3,4),5 => 12
    mut i32 i = 0;
    while (i < 2) {
        d = addbox(d, mkbox(mkpair(1, 0), 0));    // +1 each time
        i = i + 1;
    }
    // d.p.a = 5, d.p.b=4, extra=5 => 14
    sumb(d) + sump(d.p)
}
