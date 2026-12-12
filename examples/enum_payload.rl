enum OptionI { Some(i32), None }

i32 unwrap_or(OptionI o, i32 d) {
    match (o) {
        OptionI.Some(x) => x,
        OptionI.None => d,
    }
}

i32 main() {
    mut OptionI a = OptionI.Some(42);
    mut OptionI b = OptionI.None;
    unwrap_or(a, 0) + unwrap_or(b, 5)
}
