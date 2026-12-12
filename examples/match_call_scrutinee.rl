enum MaybeI { Some(i32), None }
MaybeI mk_some(i32 x) { MaybeI.Some(x) }
MaybeI mk_none() { MaybeI.None }

i32 main() {
    mut i32 a = match (mk_some(40)) {
        MaybeI.Some(x) => x,
        MaybeI.None => 0,
    };
    mut i32 b = match (mk_none()) {
        MaybeI.Some(x) => x,
        MaybeI.None => 2,
    };
    a + b
}
