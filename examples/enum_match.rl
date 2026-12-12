enum Color { Red, Green, Blue }

i32 to_int(Color c) {
    match (c) {
        Color.Red => 10,
        Color.Green => 20,
        Color.Blue => 30,
        _ => 0,
    }
}

i32 main() {
    to_int(Color.Blue)
}
