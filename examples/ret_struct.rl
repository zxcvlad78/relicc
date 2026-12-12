struct Pair { i32 a; i32 b; }

Pair mk(i32 a, i32 b) { Pair { a: a, b: b } }

i32 main() {
    mut Pair p = mk(20, 22);
    p.a + p.b
}
