struct Pair { i32 a; i32 b; }
Pair mk(i32 a, i32 b) { Pair { a: a, b: b } }
i32 sum(Pair p) { p.a + p.b }

enum MaybeI { Some(i32), None }
MaybeI mk_some(i32 x) { MaybeI.Some(x) }
MaybeI mk_none() { MaybeI.None }
i32 unwrap_or(MaybeI v, i32 d) { match(v){ MaybeI.Some(x)=>x, MaybeI.None=>d } }

i32 main() {
    mut Pair p = mk(10, 20);
    mut MaybeI a = mk_some(sum(p));
    mut MaybeI b = mk_none();
    // aggregate-returning calls used directly as args
    sum(mk(1, 2)) + unwrap_or(mk_some(5), 0) + unwrap_or(mk_none(), 1) + unwrap_or(a,0) + unwrap_or(b,0)
}
