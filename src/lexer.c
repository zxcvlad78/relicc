#include "lexer.h"
#include <ctype.h>
#include <string.h>
#include <stdlib.h>

static char peek(Lexer *l) {
    if (l->pos >= l->len) return '\0';
    return l->src[l->pos];
}

static char peek2(Lexer *l) {
    if (l->pos + 1 >= l->len) return '\0';
    return l->src[l->pos + 1];
}

static char advance(Lexer *l) {
    char c = peek(l);
    if (c == '\0') return c;
    l->pos++;
    if (c == '\n') { l->line++; l->col = 1; }
    else l->col++;
    return c;
}

static bool match(Lexer *l, char expected) {
    if (peek(l) != expected) return false;
    advance(l);
    return true;
}

static Token make_token(Lexer *l, TokenKind kind, const char *start, size_t len, size_t line, size_t col) {
    Token t;
    t.kind = kind;
    t.start = start;
    t.len = len;
    t.loc = src_loc(l->file, line, col);
    t.int_value = 0;
    return t;
}

static void skip_ws_and_comments(Lexer *l) {
    for (;;) {
        char c = peek(l);
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f') {
            advance(l);
            continue;
        }
        if (c == '/' && peek2(l) == '/') {
            while (peek(l) != '\0' && peek(l) != '\n') advance(l);
            continue;
        }
        if (c == '/' && peek2(l) == '*') {
            size_t sl = l->line, sc = l->col;
            advance(l); advance(l); // /*
            bool closed = false;
            while (peek(l) != '\0') {
                if (peek(l) == '*' && peek2(l) == '/') {
                    advance(l); advance(l);
                    closed = true;
                    break;
                }
                advance(l);
            }
            if (!closed) {
                diag_error(l->diag, src_loc(l->file, sl, sc), "unterminated block comment");
            }
            continue;
        }
        break;
    }
}

static bool is_ident_start(char c) { return isalpha((unsigned char)c) || c == '_'; }
static bool is_ident_cont(char c) { return isalnum((unsigned char)c) || c == '_'; }

static TokenKind keyword_kind(const char *s, size_t len) {
    #define KW(lit, kind) if (len == strlen(lit) && memcmp(s, lit, len) == 0) return kind
    KW("mut", TOK_MUT);
    KW("if", TOK_IF);
    KW("else", TOK_ELSE);
    KW("while", TOK_WHILE);
    KW("for", TOK_FOR);
    KW("break", TOK_BREAK);
    KW("continue", TOK_CONTINUE);
    KW("return", TOK_RETURN);
    KW("true", TOK_TRUE);
    KW("false", TOK_FALSE);
    KW("struct", TOK_STRUCT);
    KW("enum", TOK_ENUM);
    KW("match", TOK_MATCH);
    KW("import", TOK_IMPORT);
    KW("pub", TOK_PUB);
    KW("extern", TOK_EXTERN);
    KW("as", TOK_AS);
    KW("sizeof", TOK_SIZEOF);
    KW("alignof", TOK_ALIGNOF);
    KW("i8", TOK_I8);
    KW("i16", TOK_I16);
    KW("i32", TOK_I32);
    KW("i64", TOK_I64);
    KW("u8", TOK_U8);
    KW("u16", TOK_U16);
    KW("u32", TOK_U32);
    KW("u64", TOK_U64);
    KW("isize", TOK_ISIZE);
    KW("usize", TOK_USIZE);
    KW("bool", TOK_BOOL);
    KW("char", TOK_CHAR_KW);
    KW("void", TOK_VOID);
    #undef KW
    return TOK_IDENT;
}

void lexer_init(Lexer *l, const char *src, size_t len, const char *file, Diag *diag) {
    l->src = src;
    l->len = len;
    l->pos = 0;
    l->line = 1;
    l->col = 1;
    l->file = file;
    l->diag = diag;
}

static Token lex_string(Lexer *l, size_t line, size_t col, const char *start) {
    // opening quote already consumed
    while (peek(l) != '\0' && peek(l) != '"') {
        char c = advance(l);
        if (c == '\\') {
            if (peek(l) != '\0') advance(l);
        }
        if (c == '\n') {
            diag_error(l->diag, src_loc(l->file, line, col), "unterminated string literal");
            break;
        }
    }
    if (peek(l) == '"') advance(l);
    else diag_error(l->diag, src_loc(l->file, line, col), "unterminated string literal");
    size_t len = (size_t)((l->src + l->pos) - start);
    return make_token(l, TOK_STRING, start, len, line, col);
}

static Token lex_char(Lexer *l, size_t line, size_t col, const char *start) {
    // opening ' consumed
    long long val = 0;
    if (peek(l) == '\\') {
        advance(l);
        char esc = advance(l);
        switch (esc) {
            case 'n': val = '\n'; break;
            case 'r': val = '\r'; break;
            case 't': val = '\t'; break;
            case '0': val = '\0'; break;
            case '\\': val = '\\'; break;
            case '\'': val = '\''; break;
            default: val = (unsigned char)esc; break;
        }
    } else if (peek(l) != '\0' && peek(l) != '\'') {
        val = (unsigned char)advance(l);
    }
    if (peek(l) == '\'') advance(l);
    else diag_error(l->diag, src_loc(l->file, line, col), "unterminated char literal");
    Token t = make_token(l, TOK_CHAR, start, (size_t)((l->src + l->pos) - start), line, col);
    t.int_value = val;
    return t;
}

Token lexer_next(Lexer *l) {
    skip_ws_and_comments(l);
    size_t line = l->line;
    size_t col = l->col;
    const char *start = l->src + l->pos;
    char c = peek(l);
    if (c == '\0') return make_token(l, TOK_EOF, start, 0, line, col);

    if (is_ident_start(c)) {
        while (is_ident_cont(peek(l))) advance(l);
        size_t len = (size_t)((l->src + l->pos) - start);
        TokenKind k = keyword_kind(start, len);
        return make_token(l, k, start, len, line, col);
    }

    if (isdigit((unsigned char)c)) {
        while (isdigit((unsigned char)peek(l))) advance(l);
        /* float literal: digits '.' digits */
        if (peek(l) == '.' && isdigit((unsigned char)peek2(l))) {
            advance(l); /* consume '.' */
            while (isdigit((unsigned char)peek(l))) advance(l);
            bool is_f32 = false;
            if (peek(l) == 'f' || peek(l) == 'F') { is_f32 = true; advance(l); }
            size_t len = (size_t)((l->src + l->pos) - start);
            Token t = make_token(l, TOK_FLOAT, start, len, line, col);
            /* parse simple decimal float */
            double v = 0.0;
            size_t i = 0;
            while (i < len && start[i] >= '0' && start[i] <= '9') { v = v * 10.0 + (start[i]-'0'); i++; }
            if (i < len && start[i] == '.') {
                i++;
                double base = 0.1;
                while (i < len && start[i] >= '0' && start[i] <= '9') { v += (start[i]-'0') * base; base *= 0.1; i++; }
            }
            t.float_value = v;
            t.int_value = 0;
            t.float_is_f32 = is_f32;
            return t;
        }
        size_t len = (size_t)((l->src + l->pos) - start);
        Token t = make_token(l, TOK_INT, start, len, line, col);
        long long v = 0;
        for (size_t i = 0; i < len; i++) {
            v = v * 10 + (start[i] - '0');
        }
        t.int_value = v;
        return t;
    }

    advance(l);
    switch (c) {
        case '(': return make_token(l, TOK_LPAREN, start, 1, line, col);
        case ')': return make_token(l, TOK_RPAREN, start, 1, line, col);
        case '{': return make_token(l, TOK_LBRACE, start, 1, line, col);
        case '}': return make_token(l, TOK_RBRACE, start, 1, line, col);
        case '[': return make_token(l, TOK_LBRACKET, start, 1, line, col);
        case ']': return make_token(l, TOK_RBRACKET, start, 1, line, col);
        case ',': return make_token(l, TOK_COMMA, start, 1, line, col);
        case ';': return make_token(l, TOK_SEMI, start, 1, line, col);
        case '.':
            if (peek(l) == '.' && peek2(l) == '.') { advance(l); advance(l); return make_token(l, TOK_ELLIPSIS, start, 3, line, col); }
            return make_token(l, TOK_DOT, start, 1, line, col);
        case '+': return make_token(l, TOK_PLUS, start, 1, line, col);
        case '*': return make_token(l, TOK_STAR, start, 1, line, col);
        case '%': return make_token(l, TOK_PERCENT, start, 1, line, col);
        case ':':
            if (match(l, ':')) return make_token(l, TOK_COLONCOLON, start, 2, line, col);
            return make_token(l, TOK_COLON, start, 1, line, col);
        case '-':
            if (match(l, '>')) return make_token(l, TOK_ARROW, start, 2, line, col);
            return make_token(l, TOK_MINUS, start, 1, line, col);
        case '/': return make_token(l, TOK_SLASH, start, 1, line, col);
        case '!':
            if (match(l, '=')) return make_token(l, TOK_NE, start, 2, line, col);
            return make_token(l, TOK_BANG, start, 1, line, col);
        case '=':
            if (match(l, '=')) return make_token(l, TOK_EQ, start, 2, line, col);
            if (match(l, '>')) return make_token(l, TOK_FATARROW, start, 2, line, col);
            return make_token(l, TOK_ASSIGN, start, 1, line, col);
        case '<':
            if (match(l, '=')) return make_token(l, TOK_LE, start, 2, line, col);
            return make_token(l, TOK_LT, start, 1, line, col);
        case '>':
            if (match(l, '=')) return make_token(l, TOK_GE, start, 2, line, col);
            return make_token(l, TOK_GT, start, 1, line, col);
        case '&':
            if (match(l, '&')) return make_token(l, TOK_ANDAND, start, 2, line, col);
            return make_token(l, TOK_AMP, start, 1, line, col);
        case '|':
            if (match(l, '|')) return make_token(l, TOK_OROR, start, 2, line, col);
            break;
        case '"':
            return lex_string(l, line, col, start);
        case '\'':
            return lex_char(l, line, col, start);
        default: break;
    }

    diag_error(l->diag, src_loc(l->file, line, col), "unexpected character '%c'", c);
    return make_token(l, TOK_EOF, start, 1, line, col);
}
