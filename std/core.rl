pub i32 clamp(i32 x, i32 lo, i32 hi) {
    if (x < lo) { return lo; }
    if (x > hi) { return hi; }
    x
}
