import agg;
extern "C" i32 abs(i32 x);

i32 main() {
    mut Pair p = addp(mk(10, 11), mk(10, 10));
    mut MaybeI m = some(sum(p));
    unwrap_or(m, 0) + unwrap_or(none(), 1) + abs(0 - 0)
}
