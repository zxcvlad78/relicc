i32 fib(i32 n) {
    if (n <= 1) {
        return n;
    }
    fib(n - 1) + fib(n - 2)
}

i32 main() {
    fib(10)
}
