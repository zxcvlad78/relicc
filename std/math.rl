pub i32 abs(i32 x) {
    if (x < 0) { return 0 - x; }
    x
}

pub i32 max(i32 a, i32 b) {
    if (a > b) { return a; }
    b
}

pub i32 min(i32 a, i32 b) {
    if (a < b) { return a; }
    b
}
