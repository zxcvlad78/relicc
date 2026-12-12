struct Pair { i32 a; i32 b; }
Pair mk(i32 a, i32 b) { Pair { a: a, b: b } }
Pair addp(Pair x, Pair y) { Pair { a: x.a + y.a, b: x.b + y.b } }
i32 sum(Pair p) { p.a + p.b }

Pair make() { addp(mk(10, 11), mk(10, 11)) }

i32 main() {
    sum(make()) + sum(addp(mk(1,2), mk(-1, -2)))
}
