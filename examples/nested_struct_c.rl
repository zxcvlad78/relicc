struct Pair { i32 a; i32 b; }
struct Box { Pair p; i32 extra; }
Box mkbox(Pair p, i32 e) { Box { p: p, extra: e } }
i32 sump(Pair p) { p.a + p.b }
i32 sumb(Box b) { sump(b.p) + b.extra }
i32 main() {
    mut Box b = mkbox(Pair { a: 20, b: 19 }, 3);
    sumb(b)
}
