extern "C" i32 abs(i32 x);

pub struct Pair { i32 a; i32 b; }
pub enum MaybeI { Some(i32), None }

pub i32 pair_sum(Pair p) { p.a + p.b }

pub i32 unwrap_or(MaybeI v, i32 d) {
    match (v) {
        MaybeI.Some(x) => x,
        MaybeI.None => d,
    }
}

pub i32 norm(i32 x) { abs(x) }
