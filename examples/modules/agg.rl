pub struct Pair { i32 a; i32 b; }
pub enum MaybeI { Some(i32), None }

pub Pair mk(i32 a, i32 b) { Pair { a: a, b: b } }
pub Pair addp(Pair x, Pair y) { Pair { a: x.a + y.a, b: x.b + y.b } }
pub i32 sum(Pair p) { p.a + p.b }

pub MaybeI some(i32 x) { MaybeI.Some(x) }
pub MaybeI none() { MaybeI.None }
pub i32 unwrap_or(MaybeI v, i32 d) { match(v){ MaybeI.Some(x)=>x, MaybeI.None=>d } }
