import std.str;

i32 main() {
    mut usize n = slen("hello");
    mut usize z = slen("");
    (n as i32) + (z as i32)
}
