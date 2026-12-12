extern "C" i32 abs(i32 x);

enum Sign { Neg(i32), Pos(i32), Zero }

i32 norm(Sign s) {
    match (s) {
        Sign.Neg(x) => abs(x),
        Sign.Pos(x) => x,
        Sign.Zero => 0,
    }
}

i32 main() {
    mut Sign a = Sign.Neg(0 - 20);
    mut Sign b = Sign.Pos(22);
    norm(a) + norm(b)
}
