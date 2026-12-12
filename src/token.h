#ifndef RELIC_TOKEN_H
#define RELIC_TOKEN_H

#include <stddef.h>
#include "diag.h"

typedef enum {
    TOK_EOF = 0,
    TOK_IDENT,
    TOK_INT,
    TOK_FLOAT,
    TOK_STRING,
    TOK_CHAR,
    // keywords
    TOK_MUT,
    TOK_IF,
    TOK_ELSE,
    TOK_WHILE,
    TOK_FOR,
    TOK_BREAK,
    TOK_CONTINUE,
    TOK_RETURN,
    TOK_TRUE,
    TOK_FALSE,
    TOK_STRUCT,
    TOK_ENUM,
    TOK_MATCH,
    TOK_IMPORT,
    TOK_PUB,
    TOK_EXTERN,
    TOK_AS,
    TOK_SIZEOF,
    TOK_ALIGNOF,
    // type keywords
    TOK_I8, TOK_I16, TOK_I32, TOK_I64,
    TOK_U8, TOK_U16, TOK_U32, TOK_U64,
    TOK_ISIZE, TOK_USIZE,
    TOK_BOOL, TOK_CHAR_KW, TOK_VOID,
    // punctuation/operators
    TOK_LPAREN,
    TOK_RPAREN,
    TOK_LBRACE,
    TOK_RBRACE,
    TOK_LBRACKET,
    TOK_RBRACKET,
    TOK_COMMA,
    TOK_SEMI,
    TOK_COLON,
    TOK_COLONCOLON,
    TOK_ARROW,
    TOK_FATARROW,
    TOK_DOT,
    TOK_ELLIPSIS,
    TOK_AMP,
    TOK_PLUS,
    TOK_MINUS,
    TOK_STAR,
    TOK_SLASH,
    TOK_PERCENT,
    TOK_BANG,
    TOK_ASSIGN,
    TOK_EQ,
    TOK_NE,
    TOK_LT,
    TOK_GT,
    TOK_LE,
    TOK_GE,
    TOK_ANDAND,
    TOK_OROR,
} TokenKind;

typedef struct {
    TokenKind kind;
    const char *start;
    size_t len;
    SrcLoc loc;
    long long int_value; // for TOK_INT / TOK_CHAR
    double float_value;  // for TOK_FLOAT
    bool float_is_f32;   // 1.0f
} Token;

const char *token_kind_name(TokenKind k);

#endif
