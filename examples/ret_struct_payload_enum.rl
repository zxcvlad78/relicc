struct Point { i32 x; i32 y; }
enum MaybeP { Some(Point), None }

MaybeP mk(Point p) { MaybeP.Some(p) }
MaybeP none() { MaybeP.None }

i32 sum(Point p) { p.x + p.y }

i32 get(MaybeP v, i32 d) {
    match (v) {
        MaybeP.Some(p) => sum(p),
        MaybeP.None => d,
    }
}

i32 main() {
    mut Point p = Point { x: 20, y: 22 };
    get(mk(p), 0) + get(none(), 0)
}
