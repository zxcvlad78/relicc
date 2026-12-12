struct Pair { i32 a; i32 b; }
enum MaybeI { Some(i32), None }

Pair mk(i32 a, i32 b) { Pair { a: a, b: b } }
i32 sum(Pair p) { p.a + p.b }
MaybeI some(i32 x) { MaybeI.Some(x) }
MaybeI none() { MaybeI.None }
i32 unwrap_or(MaybeI v, i32 d) { match(v){ MaybeI.Some(x)=>x, MaybeI.None=>d } }

Pair pick(bool cond) {
    if (cond) { return mk(20, 22); }
    return mk(1, 1);
}

i32 main() {
    mut Pair p = mk(0, 0);
    mut i32 i = 0;
    while (i < 2) {
        if (i == 0) { p = pick(true); } else { p = pick(false); }
        i = i + 1;
    }
    // p is (1,1) after loop; exercise aggregate return/assignment in conditional flow
    mut MaybeI m = none();
    if (sum(p) == 2) { m = some(sum(mk(19, 21))); } else { m = none(); }
    sum(p) + unwrap_or(m, 0)
}
