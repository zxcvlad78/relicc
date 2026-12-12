struct Pair { i32 a; i32 b; }
struct Box { Pair p; i32 extra; }
Box mkbox(Pair p, i32 e) { Box { p: p, extra: e } }
i32 main() {
    mut Box b = mkbox(Pair { a: 20, b: 19 }, 3);
    b.p.a + b.p.b + b.extra
}
