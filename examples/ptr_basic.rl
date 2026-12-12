i32 main() {
    mut i32 x = 41;
    *mut i32 p = &x;
    *p = *p + 1;
    x
}
