extern "C" i32 puts(*char s);
extern "C" i32 putchar(i32 c);

pub i32 println(*char s) {
    puts(s)
}
