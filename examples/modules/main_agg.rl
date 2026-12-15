import agg;
extern "C" i32 abs(i32 x);

i32 main() {
    mut agg::Pair p = agg::addp(agg::mk(10, 11), agg::mk(10, 10));
    mut agg::MaybeI m = agg::some(agg::sum(p));
    agg::unwrap_or(m, 0) + agg::unwrap_or(agg::none(), 1) + abs(0 - 0)
}
