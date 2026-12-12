struct Point { i32 x; i32 y; }
enum MaybeP { Some(Point), None }

i32 getx(MaybeP v, i32 d) {
    match (v) {
        MaybeP.Some(p) => p.x,
        MaybeP.None => d,
    }
}

i32 main() {
    mut Point p = Point { x: 7, y: 9 };
    mut MaybeP a = MaybeP.Some(p);
    getx(a, 0)
}
