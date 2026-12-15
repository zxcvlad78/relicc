import std.str;

i32 main() {
    mut usize n = str::slen("hello");
    mut usize z = str::slen("");
    (n as i32) + (z as i32)
}
