struct Point {
    i32 x;
    i32 y;
}

i32 sum_point(Point p) {
    p.x + p.y
}

i32 main() {
    mut Point p = Point { x: 20, y: 22 };
    p.x = p.x + 0;
    sum_point(p)
}
