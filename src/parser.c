#include "parser.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static void advance_p(Parser *p) { p->prev = p->cur; p->cur = lexer_next(p->lx); }
static bool check(Parser *p, TokenKind k) { return p->cur.kind == k; }
static bool at_end(Parser *p) { return p->cur.kind == TOK_EOF; }
static bool match_p(Parser *p, TokenKind k) { if (!check(p, k)) return false; advance_p(p); return true; }
static void error_at(Parser *p, Token tok, const char *msg) {
    if (p->panic) return;
    p->panic = true;
    p->had_error = true;
    diag_error(p->diag, tok.loc, "%s", msg);
}
static void error_at_cur(Parser *p, const char *msg) { error_at(p, p->cur, msg); }
static Token consume(Parser *p, TokenKind k, const char *msg) {
    if (p->cur.kind == k) { advance_p(p); return p->prev; }
    error_at_cur(p, msg); return p->cur;
}

static bool is_type_start(TokenKind k) {
    return k == TOK_I8||k==TOK_I16||k==TOK_I32||k==TOK_I64||k==TOK_U8||k==TOK_U16||k==TOK_U32||k==TOK_U64||
           k==TOK_ISIZE||k==TOK_USIZE||k==TOK_BOOL||k==TOK_CHAR_KW||k==TOK_VOID||k==TOK_IDENT||k==TOK_STAR;
}

static TypeRef parse_type(Parser *p);
static Expr *parse_expression(Parser *p);
static Expr *parse_assignment(Parser *p);
static Block parse_block(Parser *p);
static Stmt *parse_statement(Parser *p);

static TypeRef parse_type(Parser *p) {
    TypeRef t; memset(&t,0,sizeof(t)); t.loc = p->cur.loc;
    if (match_p(p, TOK_STAR)) {
        t.is_ptr = true;
        t.ptr_mut = false;
        if (match_p(p, TOK_MUT)) t.ptr_mut = true;
        TypeRef *inner = (TypeRef*)arena_alloc(p->arena, sizeof(TypeRef), sizeof(void*));
        *inner = parse_type(p);
        t.inner = inner;
        t.name = inner->name; t.name_len = inner->name_len;
        return t;
    }
    if (is_type_start(p->cur.kind) && p->cur.kind != TOK_STAR) {
        Token t0 = p->cur;
        t.name = t0.start; t.name_len = t0.len;
        advance_p(p);
        if (t0.kind == TOK_IDENT && match_p(p, TOK_COLONCOLON)) {
            Token t1 = consume(p, TOK_IDENT, "expected type name after '::'");
            t.ns = t0.start; t.ns_len = t0.len;
            t.name = t1.start; t.name_len = t1.len;
        }
        return t;
    }
    error_at_cur(p, "expected type");
    return t;
}

static Expr *parse_primary(Parser *p);

static bool looks_like_generic_args(Parser *p) {
    Lexer saved = *p->lx; Token saved_cur = p->cur; Token saved_prev = p->prev; bool sp=p->panic, she=p->had_error;
    advance_p(p); // <
    bool ok = true;
    if (!is_type_start(p->cur.kind)) ok = false;
    else {
        // consume type tokens crudely
        if (p->cur.kind == TOK_STAR) { advance_p(p); if (p->cur.kind==TOK_MUT) advance_p(p); }
        if (!is_type_start(p->cur.kind)) ok=false;
        else { advance_p(p); }
        while (ok && match_p(p, TOK_COMMA)) {
            if (p->cur.kind == TOK_STAR) { advance_p(p); if (p->cur.kind==TOK_MUT) advance_p(p); }
            if (!is_type_start(p->cur.kind)) { ok=false; break; }
            advance_p(p);
        }
        if (ok && !match_p(p, TOK_GT)) ok=false;
        if (ok && !check(p, TOK_LPAREN)) ok=false;
    }
    *p->lx=saved; p->cur=saved_cur; p->prev=saved_prev; p->panic=sp; p->had_error=she;
    return ok;
}

static Expr *parse_postfix(Parser *p) {
    Expr *e = parse_primary(p);
    for (;;) {
        if (check(p, TOK_LT) && e->kind == EXPR_IDENT && looks_like_generic_args(p)) {
            advance_p(p); // <
            Expr *call = ast_new_expr(p->arena, EXPR_CALL, e->loc);
            call->as.call.callee = e;
            TypeRef t = parse_type(p);
            typereflist_push(p->arena, &call->as.call.type_args, t);
            while (match_p(p, TOK_COMMA)) { TypeRef t2 = parse_type(p); typereflist_push(p->arena, &call->as.call.type_args, t2); }
            consume(p, TOK_GT, "expected '>' after generic type arguments");
            consume(p, TOK_LPAREN, "expected '(' after generic type arguments");
            if (!check(p, TOK_RPAREN)) {
                do { exprlist_push(p->arena, &call->as.call.args, parse_expression(p)); } while (match_p(p, TOK_COMMA));
            }
            consume(p, TOK_RPAREN, "expected ')' after arguments");
            e = call;
            continue;
        }
        if (match_p(p, TOK_LPAREN)) {
            Expr *call = ast_new_expr(p->arena, EXPR_CALL, e->loc);
            call->as.call.callee = e;
            if (!check(p, TOK_RPAREN)) {
                do { exprlist_push(p->arena, &call->as.call.args, parse_expression(p)); } while (match_p(p, TOK_COMMA));
            }
            consume(p, TOK_RPAREN, "expected ')' after arguments");
            e = call;
            continue;
        }
        if (match_p(p, TOK_DOT)) {
            Token name = consume(p, TOK_IDENT, "expected field name after '.'");
            Expr *f = ast_new_expr(p->arena, EXPR_FIELD, name.loc);
            f->as.field.base = e; f->as.field.name = name.start; f->as.field.name_len = name.len;
            e = f; continue;
        }
        if (match_p(p, TOK_LBRACKET)) {
            Expr *idx = parse_expression(p);
            consume(p, TOK_RBRACKET, "expected ']' after index");
            Expr *x = ast_new_expr(p->arena, EXPR_INDEX, e->loc);
            x->as.index.base = e; x->as.index.index = idx; e = x; continue;
        }
        if (match_p(p, TOK_AS)) {
            TypeRef t = parse_type(p);
            Expr *c = ast_new_expr(p->arena, EXPR_CAST, e->loc);
            c->as.cast.expr = e; c->as.cast.type = t; e = c; continue;
        }
        break;
    }
    return e;
}

static Expr *parse_unary(Parser *p) {
    if (check(p, TOK_BANG) || check(p, TOK_MINUS)) {
        Token op = p->cur; advance_p(p);
        Expr *right = parse_unary(p);
        Expr *e = ast_new_expr(p->arena, EXPR_UNARY, op.loc); e->as.unary.op = op; e->as.unary.right = right; return e;
    }
    if (match_p(p, TOK_STAR)) {
        Token op = p->prev; Expr *right = parse_unary(p);
        Expr *e = ast_new_expr(p->arena, EXPR_DEREF, op.loc); e->as.deref = right; return e;
    }
    if (match_p(p, TOK_AMP)) {
        Token op = p->prev;
        bool m = false; if (match_p(p, TOK_MUT)) m = true;
        Expr *right = parse_unary(p);
        Expr *e = ast_new_expr(p->arena, EXPR_ADDR, op.loc); e->as.addr.expr = right; e->as.addr.is_mut = m; return e;
    }
    return parse_postfix(p);
}

static int precedence(TokenKind k) {
    switch (k) {
        case TOK_OROR: return 1;
        case TOK_ANDAND: return 2;
        case TOK_EQ: case TOK_NE: return 3;
        case TOK_LT: case TOK_GT: case TOK_LE: case TOK_GE: return 4;
        case TOK_PLUS: case TOK_MINUS: return 5;
        case TOK_STAR: case TOK_SLASH: case TOK_PERCENT: return 6;
        default: return 0;
    }
}

static Expr *parse_binary(Parser *p, int min_prec) {
    Expr *left = parse_unary(p);
    for (;;) {
        int prec = precedence(p->cur.kind);
        if (prec < min_prec) break;
        Token op = p->cur; advance_p(p);
        Expr *right = parse_binary(p, prec + 1);
        Expr *e = ast_new_expr(p->arena, EXPR_BINARY, op.loc);
        e->as.binary.left = left; e->as.binary.op = op; e->as.binary.right = right; left = e;
    }
    return left;
}

static Expr *parse_assignment(Parser *p) {
    Expr *left = parse_binary(p, 1);
    if (match_p(p, TOK_ASSIGN)) {
        Token eq = p->prev;
        Expr *value = parse_assignment(p);
        Expr *e = ast_new_expr(p->arena, EXPR_ASSIGN, eq.loc);
        e->as.assign.left = left; e->as.assign.value = value; return e;
    }
    return left;
}

static Expr *parse_expression(Parser *p) { return parse_assignment(p); }

static bool token_text_eq(Token t, const char *s) { return t.len == strlen(s) && memcmp(t.start, s, t.len) == 0; }

static Expr *parse_struct_lit(Parser *p, Token name_tok, Token ns_tok, bool has_ns) {
    // Name { field: expr, ... }  (only when looks like struct literal)
    Expr *e = ast_new_expr(p->arena, EXPR_STRUCT_LIT, name_tok.loc);
    if (has_ns) { e->as.struct_lit.ns = ns_tok.start; e->as.struct_lit.ns_len = ns_tok.len; }
    e->as.struct_lit.name = name_tok.start; e->as.struct_lit.name_len = name_tok.len;
    consume(p, TOK_LBRACE, "expected '{' in struct literal");
    if (!check(p, TOK_RBRACE)) {
        do {
            FieldInit fi; memset(&fi,0,sizeof(fi));
            Token fn = consume(p, TOK_IDENT, "expected field name");
            fi.name = fn.start; fi.name_len = fn.len; fi.loc = fn.loc;
            consume(p, TOK_COLON, "expected ':' after field name");
            fi.value = parse_expression(p);
            fieldinitlist_push(p->arena, &e->as.struct_lit.fields, fi);
        } while (match_p(p, TOK_COMMA));
    }
    consume(p, TOK_RBRACE, "expected '}' after struct literal");
    return e;
}

static bool looks_like_struct_lit(Parser *p) {
    // current is IDENT, next is '{' and then IDENT ':' (heuristic)
    // also supports ns::Name { ... }
    if (p->cur.kind != TOK_IDENT) return false;
    Lexer saved=*p->lx; Token sc=p->cur, sp=p->prev; bool span=p->panic, she=p->had_error;
    advance_p(p); // ident
    if (p->cur.kind == TOK_COLONCOLON) {
        advance_p(p); // ::
        if (p->cur.kind == TOK_IDENT) advance_p(p); else { *p->lx=saved; p->cur=sc; p->prev=sp; p->panic=span; p->had_error=she; return false; }
    }
    bool ok = false;
    if (p->cur.kind == TOK_LBRACE) {
        advance_p(p); // {
        if (p->cur.kind == TOK_RBRACE) ok = true;
        else if (p->cur.kind == TOK_IDENT) {
            advance_p(p);
            ok = (p->cur.kind == TOK_COLON);
        }
    }
    *p->lx=saved; p->cur=sc; p->prev=sp; p->panic=span; p->had_error=she;
    return ok;
}

static Pattern parse_pattern(Parser *p) {
    Pattern pat; memset(&pat,0,sizeof(pat)); pat.loc = p->cur.loc;
    if (match_p(p, TOK_INT)) { pat.kind=PAT_INT; pat.int_value=p->prev.int_value; return pat; }
    if (match_p(p, TOK_TRUE)) { pat.kind=PAT_BOOL; pat.bool_value=true; return pat; }
    if (match_p(p, TOK_FALSE)) { pat.kind=PAT_BOOL; pat.bool_value=false; return pat; }
    if (match_p(p, TOK_IDENT)) {
        Token t = p->prev;
        if (token_text_eq(t, "_")) { pat.kind=PAT_WILDCARD; return pat; }
        // Qualified enum variant: ns::Enum.Variant(binding)
        if (check(p, TOK_COLONCOLON)) {
            Lexer saved=*p->lx; Token sc=p->cur, spv=p->prev; bool span=p->panic, she=p->had_error;
            advance_p(p); // ::
            bool ok = (p->cur.kind == TOK_IDENT);
            if (ok) { advance_p(p); ok = (p->cur.kind == TOK_DOT); }
            if (ok) { advance_p(p); ok = (p->cur.kind == TOK_IDENT); }
            *p->lx=saved; p->cur=sc; p->prev=spv; p->panic=span; p->had_error=she;
            if (ok) {
                advance_p(p); // ::
                Token en = consume(p, TOK_IDENT, "expected enum name after '::'");
                consume(p, TOK_DOT, "expected '.' before variant name");
                Token v = consume(p, TOK_IDENT, "expected variant name");
                pat.kind = PAT_ENUM_VARIANT;
                pat.ns = t.start; pat.ns_len = t.len;
                pat.name = en.start; pat.name_len = en.len;
                pat.variant = v.start; pat.variant_len = v.len;
                if (match_p(p, TOK_LPAREN)) {
                    Token b = consume(p, TOK_IDENT, "expected binding name");
                    pat.binding = b.start; pat.binding_len = b.len; pat.has_binding = true;
                    consume(p, TOK_RPAREN, "expected ')' after binding");
                }
                return pat;
            }
        }
        // Enum variant: Name.Variant or Name.Variant(binding)
        if (check(p, TOK_DOT)) {
            Lexer saved=*p->lx; Token sc=p->cur, spv=p->prev; bool span=p->panic, she=p->had_error;
            advance_p(p); // dot
            bool is_variant = (p->cur.kind == TOK_IDENT);
            if (is_variant) advance_p(p);
            *p->lx=saved; p->cur=sc; p->prev=spv; p->panic=span; p->had_error=she;
            if (is_variant) {
                advance_p(p); // dot
                Token v = consume(p, TOK_IDENT, "expected variant name");
                pat.kind = PAT_ENUM_VARIANT;
                pat.name = t.start; pat.name_len = t.len;
                pat.variant = v.start; pat.variant_len = v.len;
                if (match_p(p, TOK_LPAREN)) {
                    Token b = consume(p, TOK_IDENT, "expected binding name");
                    pat.binding = b.start; pat.binding_len = b.len; pat.has_binding = true;
                    consume(p, TOK_RPAREN, "expected ')' after binding");
                }
                return pat;
            }
        }
        pat.kind = PAT_IDENT; pat.name = t.start; pat.name_len = t.len; return pat;
    }
    error_at_cur(p, "expected pattern");
    return pat;
}

static Expr *parse_match(Parser *p) {
    Token mt = consume(p, TOK_MATCH, "expected 'match'");
    consume(p, TOK_LPAREN, "expected '(' after match");
    Expr *val = parse_expression(p);
    consume(p, TOK_RPAREN, "expected ')' after match expression");
    consume(p, TOK_LBRACE, "expected '{' for match body");
    Expr *e = ast_new_expr(p->arena, EXPR_MATCH, mt.loc);
    e->as.match.expr = val;
    while (!check(p, TOK_RBRACE) && !at_end(p)) {
        MatchArm arm; memset(&arm,0,sizeof(arm));
        arm.loc = p->cur.loc;
        arm.pat = parse_pattern(p);
        if (!(match_p(p, TOK_FATARROW) || match_p(p, TOK_ARROW))) error_at_cur(p, "expected '=>' after pattern");
        if (check(p, TOK_LBRACE)) {
            // parse block as expression
            Block b = parse_block(p);
            Expr *be = ast_new_expr(p->arena, EXPR_BLOCK, b.loc);
            be->as.block = b;
            arm.value = be;
        } else {
            arm.value = parse_expression(p);
        }
        matcharmlist_push(p->arena, &e->as.match.arms, arm);
        match_p(p, TOK_COMMA); // optional comma
    }
    consume(p, TOK_RBRACE, "expected '}' after match arms");
    return e;
}

static Expr *parse_primary(Parser *p) {
    if (match_p(p, TOK_INT)) { Expr *e=ast_new_expr(p->arena, EXPR_INT, p->prev.loc); e->as.int_lit=p->prev.int_value; return e; }
    if (match_p(p, TOK_FLOAT)) { Expr *e=ast_new_expr(p->arena, EXPR_FLOAT, p->prev.loc); e->as.float_lit.value=p->prev.float_value; e->as.float_lit.is_f32=p->prev.float_is_f32; return e; }
    if (match_p(p, TOK_CHAR)) { Expr *e=ast_new_expr(p->arena, EXPR_CHAR, p->prev.loc); e->as.int_lit=p->prev.int_value; return e; }
    if (match_p(p, TOK_TRUE)) { Expr *e=ast_new_expr(p->arena, EXPR_BOOL, p->prev.loc); e->as.bool_lit=true; return e; }
    if (match_p(p, TOK_FALSE)) { Expr *e=ast_new_expr(p->arena, EXPR_BOOL, p->prev.loc); e->as.bool_lit=false; return e; }
    if (match_p(p, TOK_STRING)) { Expr *e=ast_new_expr(p->arena, EXPR_STRING, p->prev.loc); e->as.str.value=p->prev.start; e->as.str.len=p->prev.len; return e; }
    if (check(p, TOK_MATCH)) return parse_match(p);
    if (match_p(p, TOK_SIZEOF)) {
        consume(p, TOK_LPAREN, "expected '(' after sizeof");
        TypeRef t = parse_type(p);
        consume(p, TOK_RPAREN, "expected ')' after sizeof type");
        Expr *e=ast_new_expr(p->arena, EXPR_SIZEOF, p->prev.loc); e->as.sizeof_type=t; return e;
    }
    if (check(p, TOK_IDENT) && looks_like_struct_lit(p)) {
        Token name = p->cur; advance_p(p);
        Token ns; memset(&ns,0,sizeof(ns)); bool has_ns=false;
        if (match_p(p, TOK_COLONCOLON)) { ns = name; has_ns=true; name = consume(p, TOK_IDENT, "expected type name after '::'"); }
        return parse_struct_lit(p, name, ns, has_ns);
    }
    if (match_p(p, TOK_IDENT)) {
        Token t = p->prev;
        Expr *e=ast_new_expr(p->arena, EXPR_IDENT, t.loc);
        if (match_p(p, TOK_COLONCOLON)) {
            Token name = consume(p, TOK_IDENT, "expected name after '::'");
            e->as.ident.ns = t.start; e->as.ident.ns_len = t.len;
            e->as.ident.name = name.start; e->as.ident.len = name.len;
        } else {
            e->as.ident.name = t.start; e->as.ident.len = t.len;
        }
        return e;
    }
    if (match_p(p, TOK_LPAREN)) {
        Expr *inner = parse_expression(p);
        consume(p, TOK_RPAREN, "expected ')' after expression");
        Expr *e=ast_new_expr(p->arena, EXPR_GROUP, p->prev.loc); e->as.group=inner; return e;
    }
    error_at_cur(p, "expected expression");
    Expr *e = ast_new_expr(p->arena, EXPR_INT, p->cur.loc); e->as.int_lit=0; return e;
}

static void synchronize_stmt(Parser *p) {
    p->panic = false;
    /* Always advance at least once to guarantee progress (avoid infinite error loops). */
    if (!at_end(p) && p->cur.kind != TOK_RBRACE) advance_p(p);
    while (!at_end(p)) {
        if (p->prev.kind == TOK_SEMI) return;
        switch (p->cur.kind) {
            case TOK_RBRACE: case TOK_IF: case TOK_WHILE: case TOK_RETURN: case TOK_MUT:
            case TOK_I32: case TOK_I64: case TOK_BOOL: case TOK_VOID: case TOK_STRUCT:
            case TOK_ENUM: case TOK_IMPORT: case TOK_PUB: case TOK_EXTERN:
                return;
            default: break;
        }
        advance_p(p);
    }
}

static bool is_builtin_type(TokenKind k) {
    return k==TOK_I8||k==TOK_I16||k==TOK_I32||k==TOK_I64||k==TOK_U8||k==TOK_U16||k==TOK_U32||k==TOK_U64||k==TOK_ISIZE||k==TOK_USIZE||k==TOK_BOOL||k==TOK_CHAR_KW||k==TOK_VOID;
}

static bool looks_like_var_decl(Parser *p) {
    if (check(p, TOK_MUT)) return true;
    if (p->cur.kind == TOK_STAR) {
        /* could be deref expr "*p = ..." or pointer type decl "*mut i32 p = ..." */
        Lexer saved=*p->lx; Token sc=p->cur, sp=p->prev; bool span=p->panic, she=p->had_error;
        advance_p(p); /* * */
        bool is_decl = false;
        if (p->cur.kind == TOK_MUT) is_decl = true;
        else if (is_builtin_type(p->cur.kind)) is_decl = true;
        else if (p->cur.kind == TOK_IDENT) {
            advance_p(p); /* ident */
            if (p->cur.kind == TOK_IDENT || p->cur.kind == TOK_STAR) is_decl = true; /* *Foo p  or * * ... */
            else is_decl = false; /* *p = ... */
        } else if (p->cur.kind == TOK_STAR) is_decl = true;
        *p->lx=saved; p->cur=sc; p->prev=sp; p->panic=span; p->had_error=she;
        return is_decl;
    }
    if (is_builtin_type(p->cur.kind)) {
        Lexer saved=*p->lx; Token sc=p->cur, sp=p->prev; bool span=p->panic, she=p->had_error;
        advance_p(p); // type
        bool ok = (p->cur.kind == TOK_IDENT);
        if (ok) { advance_p(p); ok = (p->cur.kind == TOK_ASSIGN || p->cur.kind == TOK_SEMI); }
        *p->lx=saved; p->cur=sc; p->prev=sp; p->panic=span; p->had_error=she;
        return ok;
    }
    if (p->cur.kind == TOK_IDENT) {
        Lexer saved=*p->lx; Token sc=p->cur, sp=p->prev; bool span=p->panic, she=p->had_error;
        advance_p(p); // type ident
        bool ok = (p->cur.kind == TOK_IDENT);
        if (ok) { advance_p(p); ok = (p->cur.kind == TOK_ASSIGN || p->cur.kind == TOK_SEMI); }
        *p->lx=saved; p->cur=sc; p->prev=sp; p->panic=span; p->had_error=she;
        return ok;
    }
    return false;
}

static Stmt *parse_var_decl(Parser *p) {
    Stmt *s = ast_new_stmt(p->arena, STMT_LET, p->cur.loc);
    s->as.let.is_mut = false;
    if (match_p(p, TOK_MUT)) { s->as.let.is_mut = true; s->loc = p->prev.loc; }
    s->as.let.type = parse_type(p);
    s->as.let.has_type = true;
    Token name = consume(p, TOK_IDENT, "expected variable name");
    s->as.let.name = name.start; s->as.let.name_len = name.len; s->as.let.loc = name.loc;
    if (match_p(p, TOK_ASSIGN)) s->as.let.init = parse_expression(p);
    else s->as.let.init = NULL;
    consume(p, TOK_SEMI, "expected ';' after variable declaration");
    return s;
}

static Block parse_block(Parser *p) {
    Block b; memset(&b,0,sizeof(b)); b.loc = p->cur.loc;
    consume(p, TOK_LBRACE, "expected '{'");
    while (!check(p, TOK_RBRACE) && !at_end(p)) {
        if (check(p, TOK_IF) || check(p, TOK_WHILE) || check(p, TOK_LBRACE) || check(p, TOK_MATCH)) {
            // could be tail match expr? match is expr but also sometimes used as stmt; handle as stmt/expression
            if (check(p, TOK_MATCH)) {
                // parse as expression statement or tail
                Expr *e = parse_expression(p);
                if (match_p(p, TOK_SEMI)) { Stmt *s=ast_new_stmt(p->arena, STMT_EXPR, e->loc); s->as.expr=e; stmtlist_push(p->arena,&b,s); }
                else if (check(p, TOK_RBRACE)) { b.tail = e; break; }
                else { error_at_cur(p, "expected ';' after expression"); synchronize_stmt(p); }
                continue;
            }
            Stmt *s = parse_statement(p); if (s) stmtlist_push(p->arena,&b,s); continue;
        }
        if (check(p, TOK_RETURN) || check(p, TOK_BREAK) || check(p, TOK_CONTINUE)) {
            Stmt *s = parse_statement(p); if (s) stmtlist_push(p->arena,&b,s); continue;
        }
        if (looks_like_var_decl(p)) { Stmt *s=parse_var_decl(p); if(s) stmtlist_push(p->arena,&b,s); continue; }
        Expr *e = parse_expression(p);
        if (match_p(p, TOK_SEMI)) { Stmt *s=ast_new_stmt(p->arena, STMT_EXPR, e->loc); s->as.expr=e; stmtlist_push(p->arena,&b,s); }
        else if (check(p, TOK_RBRACE)) { b.tail = e; break; }
        else { error_at_cur(p, "expected ';' after expression"); synchronize_stmt(p); }
    }
    consume(p, TOK_RBRACE, "expected '}'");
    return b;
}

static Stmt *parse_if(Parser *p) {
    Token tok = p->cur; consume(p, TOK_IF, "expected 'if'");
    consume(p, TOK_LPAREN, "expected '(' after 'if'"); Expr *cond = parse_expression(p); consume(p, TOK_RPAREN, "expected ')' after if condition");
    Block then_block = parse_block(p);
    Stmt *s = ast_new_stmt(p->arena, STMT_IF, tok.loc);
    s->as.ifs.cond = cond; s->as.ifs.then_block = then_block; s->as.ifs.has_else = false;
    if (match_p(p, TOK_ELSE)) {
        s->as.ifs.has_else = true;
        if (check(p, TOK_IF)) {
            Stmt *nested = parse_if(p);
            Block eb; memset(&eb,0,sizeof(eb)); eb.loc=nested->loc; stmtlist_push(p->arena,&eb,nested); s->as.ifs.else_block=eb;
        } else s->as.ifs.else_block = parse_block(p);
    }
    return s;
}

static Stmt *parse_while(Parser *p) {
    Token tok=p->cur; consume(p,TOK_WHILE,"expected 'while'"); consume(p,TOK_LPAREN,"expected '(' after 'while'");
    Expr *cond=parse_expression(p); consume(p,TOK_RPAREN,"expected ')' after while condition");
    Block body=parse_block(p); Stmt *s=ast_new_stmt(p->arena,STMT_WHILE,tok.loc); s->as.wh.cond=cond; s->as.wh.body=body; return s;
}

static Stmt *parse_statement(Parser *p) {
    if (check(p, TOK_IF)) return parse_if(p);
    if (check(p, TOK_WHILE)) return parse_while(p);
    if (match_p(p, TOK_RETURN)) {
        Stmt *s=ast_new_stmt(p->arena,STMT_RETURN,p->prev.loc);
        if (!check(p,TOK_SEMI)) s->as.ret=parse_expression(p); else s->as.ret=NULL;
        consume(p,TOK_SEMI,"expected ';' after return"); return s;
    }
    if (match_p(p, TOK_BREAK)) { Stmt *s=ast_new_stmt(p->arena,STMT_BREAK,p->prev.loc); consume(p,TOK_SEMI,"expected ';' after break"); return s; }
    if (match_p(p, TOK_CONTINUE)) { Stmt *s=ast_new_stmt(p->arena,STMT_CONTINUE,p->prev.loc); consume(p,TOK_SEMI,"expected ';' after continue"); return s; }
    if (check(p, TOK_LBRACE)) { Stmt *s=ast_new_stmt(p->arena,STMT_BLOCK,p->cur.loc); s->as.block=parse_block(p); return s; }
    if (looks_like_var_decl(p)) return parse_var_decl(p);
    Expr *e=parse_expression(p); consume(p,TOK_SEMI,"expected ';' after expression");
    Stmt *s=ast_new_stmt(p->arena,STMT_EXPR,e->loc); s->as.expr=e; return s;
}

static void parse_generic_params(Parser *p, GenericParamList *out) {
    if (!match_p(p, TOK_LT)) return;
    do {
        Token name = consume(p, TOK_IDENT, "expected generic parameter name");
        GenericParam gp; gp.name=name.start; gp.name_len=name.len; gp.loc=name.loc; genericparamlist_push(p->arena,out,gp);
    } while (match_p(p, TOK_COMMA));
    consume(p, TOK_GT, "expected '>' after generic parameters");
}

static FuncDecl *parse_func(Parser *p, bool is_pub, bool is_extern, Token extern_abi_tok) {
    FuncDecl *fn = (FuncDecl*)arena_alloc(p->arena, sizeof(FuncDecl), sizeof(void*)); memset(fn,0,sizeof(*fn));
    fn->loc = p->cur.loc; fn->is_pub=is_pub; fn->is_extern=is_extern;
    if (is_extern) { fn->extern_abi = extern_abi_tok.start; fn->extern_abi_len = extern_abi_tok.len; }
    fn->ret_type = parse_type(p);
    Token name = consume(p, TOK_IDENT, "expected function name");
    fn->name=name.start; fn->name_len=name.len; fn->loc=name.loc;
    if (check(p, TOK_LT)) parse_generic_params(p, &fn->generic_params);
    fn->is_generic = fn->generic_params.count > 0;
    consume(p, TOK_LPAREN, "expected '(' after function name");
    if (!check(p, TOK_RPAREN)) {
        do {
            if (match_p(p, TOK_ELLIPSIS)) {
                fn->is_variadic = true;
                break;
            }
            Param param; memset(&param,0,sizeof(param));
            param.type=parse_type(p);
            // allow unnamed params for extern decls? require name for now
            Token pn = consume(p, TOK_IDENT, "expected parameter name");
            param.name=pn.start; param.name_len=pn.len; param.loc=pn.loc; paramlist_push(p->arena,&fn->params,param);
            if (match_p(p, TOK_COMMA)) {
                if (check(p, TOK_ELLIPSIS)) { /* handled next iteration */ }
                continue;
            }
            break;
        } while (true);
    }
    consume(p, TOK_RPAREN, "expected ')' after parameters");
    if (is_extern) {
        consume(p, TOK_SEMI, "expected ';' after extern function declaration");
        fn->has_body = false;
    } else {
        fn->body = parse_block(p);
        fn->has_body = true;
    }
    return fn;
}

static StructDecl *parse_struct(Parser *p, bool is_pub) {
    Token st = consume(p, TOK_STRUCT, "expected 'struct'");
    StructDecl *sd = (StructDecl*)arena_alloc(p->arena, sizeof(StructDecl), sizeof(void*)); memset(sd,0,sizeof(*sd));
    sd->is_pub = is_pub; sd->loc = st.loc;
    Token name = consume(p, TOK_IDENT, "expected struct name");
    sd->name=name.start; sd->name_len=name.len;
    if (check(p, TOK_LT)) parse_generic_params(p, &sd->generic_params);
    consume(p, TOK_LBRACE, "expected '{' after struct name");
    while (!check(p, TOK_RBRACE) && !at_end(p)) {
        StructField f; memset(&f,0,sizeof(f));
        f.type = parse_type(p);
        Token fn = consume(p, TOK_IDENT, "expected field name");
        f.name=fn.start; f.name_len=fn.len; f.loc=fn.loc;
        consume(p, TOK_SEMI, "expected ';' after struct field");
        // push
        if (sd->fields.count + 1 > sd->fields.cap) {
            size_t ncap = sd->fields.cap ? sd->fields.cap*2 : 4;
            StructField *ni = (StructField*)arena_alloc(p->arena, ncap*sizeof(StructField), sizeof(void*));
            if (sd->fields.items) memcpy(ni, sd->fields.items, sd->fields.count*sizeof(StructField));
            sd->fields.items=ni; sd->fields.cap=ncap;
        }
        sd->fields.items[sd->fields.count++] = f;
    }
    consume(p, TOK_RBRACE, "expected '}' after struct body");
    return sd;
}

static EnumDecl *parse_enum(Parser *p, bool is_pub) {
    Token et = consume(p, TOK_ENUM, "expected 'enum'");
    EnumDecl *ed = (EnumDecl*)arena_alloc(p->arena, sizeof(EnumDecl), sizeof(void*)); memset(ed,0,sizeof(*ed));
    ed->is_pub=is_pub; ed->loc=et.loc;
    Token name = consume(p, TOK_IDENT, "expected enum name");
    ed->name=name.start; ed->name_len=name.len;
    if (check(p, TOK_LT)) parse_generic_params(p, &ed->generic_params);
    consume(p, TOK_LBRACE, "expected '{' after enum name");
    while (!check(p, TOK_RBRACE) && !at_end(p)) {
        EnumVariant v; memset(&v,0,sizeof(v));
        Token vn = consume(p, TOK_IDENT, "expected enum variant name");
        v.name=vn.start; v.name_len=vn.len; v.loc=vn.loc;
        if (match_p(p, TOK_LPAREN)) {
            v.has_payload = true;
            if (!check(p, TOK_RPAREN)) {
                do { TypeRef t=parse_type(p); typereflist_push(p->arena,&v.payload,t); } while (match_p(p, TOK_COMMA));
            }
            consume(p, TOK_RPAREN, "expected ')' after variant payload");
        }
        enumvariantlist_push(p->arena, &ed->variants, v);
        match_p(p, TOK_COMMA); // allow comma or semicolon/newline style
        match_p(p, TOK_SEMI);
    }
    consume(p, TOK_RBRACE, "expected '}' after enum body");
    return ed;
}

static ImportDecl parse_import(Parser *p) {
    Token it = consume(p, TOK_IMPORT, "expected 'import'");
    ImportDecl d; memset(&d,0,sizeof(d)); d.loc=it.loc;
    // support import foo.bar; or import "path.rl"; optional: as alias
    if (match_p(p, TOK_STRING)) {
        Token s = p->prev;
        // strip quotes
        d.path = s.start + 1; d.path_len = s.len - 2;
    } else {
        // name-based: ident(.ident)*
        Token first = consume(p, TOK_IDENT, "expected module name");
        const char *start = first.start;
        size_t len = first.len;
        while (match_p(p, TOK_DOT)) {
            Token part = consume(p, TOK_IDENT, "expected module name part");
            len = (size_t)((part.start + part.len) - start);
        }
        d.path = start; d.path_len = len;
    }
    if (match_p(p, TOK_AS)) {
        Token a = consume(p, TOK_IDENT, "expected alias name after 'as'");
        d.alias = a.start; d.alias_len = a.len; d.has_alias = true;
    }
    consume(p, TOK_SEMI, "expected ';' after import");
    return d;
}

void parser_init(Parser *p, Lexer *lx, Arena *arena, Diag *diag) {
    p->lx=lx; p->arena=arena; p->diag=diag; p->had_error=false; p->panic=false; p->cur.kind=TOK_EOF; p->prev.kind=TOK_EOF; advance_p(p);
}

Program parse_program(Parser *p) {
    Program prog; memset(&prog,0,sizeof(prog));
    while (!at_end(p)) {
        bool is_pub = false;
        if (match_p(p, TOK_PUB)) is_pub = true;

        if (check(p, TOK_IMPORT)) {
            if (is_pub) diag_error(p->diag, p->prev.loc, "'pub' cannot be used with import");
            ImportDecl d = parse_import(p); importlist_push(p->arena, &prog.imports, d); continue;
        }
        if (check(p, TOK_STRUCT)) { StructDecl *sd = parse_struct(p, is_pub); structlist_push(p->arena, &prog.structs, sd); continue; }
        if (check(p, TOK_ENUM)) { EnumDecl *ed = parse_enum(p, is_pub); enumlist_push(p->arena, &prog.enums, ed); continue; }
        if (check(p, TOK_EXTERN)) {
            Token ext = p->cur; advance_p(p);
            Token abi; memset(&abi,0,sizeof(abi)); abi.start="C"; abi.len=1;
            if (match_p(p, TOK_STRING)) { abi = p->prev; }
            // expect function decl
            FuncDecl *fn = parse_func(p, is_pub, true, abi);
            funclist_push(p->arena, &prog.funcs, fn); (void)ext; continue;
        }
        // function
        FuncDecl *fn = parse_func(p, is_pub, false, (Token){0});
        if (fn) funclist_push(p->arena, &prog.funcs, fn);
        if (p->panic) synchronize_stmt(p);
    }
    return prog;
}
