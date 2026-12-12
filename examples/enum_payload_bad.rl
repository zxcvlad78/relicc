enum OptionI { Some(i32), None }

i32 bad(OptionI o) {
    match (o) {
        OptionI.Some(x) => x,
    }
}

i32 main() { bad(OptionI.None) }
