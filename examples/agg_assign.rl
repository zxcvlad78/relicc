struct Pair { i32 a; i32 b; }
enum MaybeP { Some(Pair), None }

Pair mk(i32 a, i32 b) { Pair { a: a, b: b } }
i32 sum(Pair p) { p.a + p.b }

MaybeP mk_some(Pair p) { MaybeP.Some(p) }
MaybeP mk_none() { MaybeP.None }
i32 unwrap_or(MaybeP v, i32 d) {
    match (v) {
        MaybeP.Some(p) => sum(p),
        MaybeP.None => d,
    }
}

i32 main() {
    mut Pair p = mk(1, 2);
    p = mk(20, 10);               // aggregate struct assign from call
    mut Pair q = mk(1, 1);
    q = p;                        // aggregate struct assign from ident
    mut Pair r = Pair { a: 0, b: 0 };
    r = Pair { a: 2, b: 3 };      // struct literal assign

    mut MaybeP m = mk_none();
    m = mk_some(q);               // payload-enum assign from call
    mut MaybeP n = mk_some(mk(1,1));
    n = m;                        // payload-enum assign from ident
    mut MaybeP k = mk_some(mk(9,9));
    k = MaybeP.None;              // no-payload variant assign

    // result: sum(q)=30 + unwrap_or(n)=30 + unwrap_or(k)=0 - sum(r)=5 + sum(p)=30 = 85? keep simple
    sum(p) + sum(q) + sum(r) + unwrap_or(n, 0) + unwrap_or(k, 100)
}
