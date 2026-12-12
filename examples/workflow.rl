struct Vec2 { i32 x; i32 y; }
enum MaybeVec { Some(Vec2), None }

i32 dot(Vec2 a, Vec2 b) {
    a.x * b.x + a.y * b.y
}

i32 use_vec(MaybeVec v) {
    match (v) {
        MaybeVec.Some(p) => p.x + p.y,
        MaybeVec.None => 0,
    }
}

i32 main() {
    mut Vec2 a = Vec2 { x: 2, y: 3 };
    mut Vec2 b = Vec2 { x: 4, y: 5 };
    mut i32 d = dot(a, b);          // 23

    mut i32 acc = 0;
    mut i32 i = 0;
    while (i < 3) {
        acc = acc + i;
        i = i + 1;
    }                                // 3

    mut MaybeVec mv = MaybeVec.Some(a);
    mut MaybeVec mn = MaybeVec.None;
    d + acc + use_vec(mv) + use_vec(mn) // 23 + 3 + 5 + 0 = 31
}
