import util;

i32 main() {
    mut util::Pair p = util::Pair { a: 10, b: 12 }; // 22
    mut util::MaybeI m = util::MaybeI.Some(20);
    mut util::MaybeI n = util::MaybeI.None;
    util::pair_sum(p) + util::unwrap_or(m, 0) + util::unwrap_or(n, 0) + util::norm(0 - 0) // 42
}
