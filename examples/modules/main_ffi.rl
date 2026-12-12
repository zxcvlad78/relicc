import util;

i32 main() {
    mut Pair p = Pair { a: 10, b: 12 }; // 22
    mut MaybeI m = MaybeI.Some(20);
    mut MaybeI n = MaybeI.None;
    pair_sum(p) + unwrap_or(m, 0) + unwrap_or(n, 0) + norm(0 - 0) // 42
}
