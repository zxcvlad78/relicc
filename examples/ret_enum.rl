enum MaybeI { Some(i32), None }
MaybeI mk(i32 x) { MaybeI.Some(x) }
i32 main() {
    mut MaybeI m = mk(7);
    match (m) { MaybeI.Some(x) => x, MaybeI.None => 0 }
}
