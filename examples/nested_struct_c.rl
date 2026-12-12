struct Pair { i32 a; i32 b; }
struct Box { Pair p; i32 extra; }

Pair mkpair(i32 a, i32 b) { Pair { a: a, b: b } }
Box mkbox(Pair p, i32 e) { Box { p: p, extra: e } }
i32 sump(Pair p) { p.a + p.b }
i32 sumb(Box b) { sump(b.p) + b.extra }

Box move_box(Box b) { mkbox(b.p, b.extra) }

i32 main() {
    mut Box b = mkbox(Pair { a: 20, b: 19 }, 3);
    mut Box c = move_box(b);
    sumb(c)
}
