T id<T>(T x) {
    x
}

i32 main() {
    mut i32 x = id<i32>(41);
    i32 y = 1;
    x = x + y;
    x
}
