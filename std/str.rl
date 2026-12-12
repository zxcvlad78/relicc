extern "C" usize strlen(*char s);

pub usize slen(*char s) {
    strlen(s)
}

pub bool is_empty(*char s) {
    strlen(s) == (0 as usize)
}
