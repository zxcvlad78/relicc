struct Point {
    i32 x;
    i32 y;
}

enum MaybeI { Some(i32), None }

i32 sum_point(Point p) {
    p.x + p.y
}

i32 unwrap_or(MaybeI v, i32 d) {
    match (v) {
        MaybeI.Some(x) => x,
        MaybeI.None => d,
    }
}

i32 main() {
    mut Point p = Point { x: 10, y: 20 };
    mut i32 base = sum_point(p);      // 30

    *mut i32 bp = &mut base;
    *bp = *bp + 5;                    // 35

    mut MaybeI m = MaybeI.Some(7);
    mut MaybeI n = MaybeI.None;
    base + unwrap_or(m, 0) + unwrap_or(n, 0)  // 42
}
