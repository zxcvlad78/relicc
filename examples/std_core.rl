import std.core;
import std.math;

i32 main() {
    core::clamp(10, 0, 5) + math::abs(0 - 3) + math::max(2, 9) + math::min(2, 9)
}
